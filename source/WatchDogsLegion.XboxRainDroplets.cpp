#define XRD_ENABLE_D3D11
#define XRD_ENABLE_D3D12
#include "xrd/xrd.h"
#include <atomic>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <safetyhook.hpp>
#include <wrl/client.h>
#include <dxgi1_4.h>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using Microsoft::WRL::ComPtr;

namespace Game
{
    HMODULE Module()
    {
        if (auto module = GetModuleHandleW(L"DuniaDemo_clang_64_dx12.dll"))
            return module;
        return GetModuleHandleW(L"DuniaDemo_clang_64_dx11.dll");
    }

    hook::pattern Pattern(std::string_view bytes)
    {
        return hook::module_pattern(Module(), bytes);
    }

    // The character wetness query returns whether the sample lies in the
    // rain map. Its output tells us whether a roof blocks that point.
    bool (*IsRainOccluded)(const float* position, bool* occluded) = nullptr;
}

namespace Rain
{
    // The weather renderer has already removed precipitation inside buildings.
    std::atomic<float> weather = 0.0f;
    std::atomic<bool> sampleCamera = false;
    std::atomic<bool> active = false;
    std::mutex mutex;

    struct Camera
    {
        RwV3d position = {};
        RwV3d forward = {};
        float intensity = 0.0f;
        bool exposed = false;
    };
    Camera latest;
    Camera frame;
    bool updated = false;

    void UpdateCamera(SafetyHookContext& ctx)
    {
        if (!sampleCamera)
            return;

        const auto intensity = weather.load();
        const auto pos = reinterpret_cast<const float*>(ctx.rsp + 0x88);
        const auto at = reinterpret_cast<const float*>(ctx.rsp + 0x78);
        alignas(16) float sample[4] = { pos[0], pos[1], pos[2] + 0.5f, 0.0f };
        bool covered = true;
        const bool exposed = Game::IsRainOccluded(sample, &covered) && !covered;

        std::lock_guard lock(mutex);
        latest = { { pos[0], pos[1], pos[2] }, { at[0], at[1], at[2] }, intensity, exposed };
        updated = true;
    }

    // The rain manager stops with the world. Take one snapshot for the next frame,
    // even when different threads record the scene and the interface.
    void NextFrame()
    {
        WaterDrops::ApplyChangedSettings();
        const bool enabled = WaterDrops::bEnabled && (weather > 0.0f || WaterDrops::bForceRain);
        sampleCamera = enabled;
        bool draw = false;
        if (enabled || active)
        {
            std::lock_guard lock(mutex);
            frame = latest;
            draw = enabled && updated && frame.exposed && (frame.intensity > 0.0f || WaterDrops::bForceRain);
            updated = false;
        }
        if (active.exchange(draw) && !draw)
            WaterDrops::Clear();
    }

    void Draw(void* resource)
    {
        // Z points up. The horizontal axis used by the lens points left.
        const auto at = frame.forward;
        const float length = std::hypot(at.x, at.y);
        const auto right = length > 0.0001f ? RwV3d{ at.y / length, -at.x / length, 0.0f } : RwV3d{ 1.0f, 0.0f, 0.0f };
        WaterDrops::right = { -right.x, -right.y, 0.0f };
        WaterDrops::at = at;
        WaterDrops::up = { right.y * at.z, -right.x * at.z, length };
        WaterDrops::pos = frame.position;
        WaterDrops::ms_rainIntensity = frame.intensity * std::clamp(0.65f + 0.35f * at.z, 0.0f, 1.0f);

        Xrd::RenderTarget target;
        target.resource = resource;
        target.state = Xrd::TARGET_STATE_RENDER_TARGET;
        Xrd::SetTarget(&target);
        WaterDrops::Process();
        WaterDrops::Render();
        Xrd::SetTarget(nullptr);
    }
}

namespace DX12
{
    // Each worker records a list independently. Keep the scene transition with
    // its list until the direct queue establishes their submission order.
    struct Pass
    {
        ID3D12Resource* rgba = nullptr;
        ID3D12Resource* bgra = nullptr;
        bool composite = false;
        bool present = false;
    };
    std::mutex mutex;
    std::unordered_map<ID3D12CommandList*, Pass> passes;
    ID3D12Resource* buffers[DXGI_MAX_SWAP_CHAIN_BUFFERS] = {};
    UINT width = 0, height = 0;
    SafetyHookInline barriers, reset, execute;
    thread_local bool drawing = false;

    void STDMETHODCALLTYPE Barriers(ID3D12GraphicsCommandList* list, UINT count, const D3D12_RESOURCE_BARRIER* items)
    {
        barriers.unsafe_call(list, count, items);
        if (!Rain::active || drawing)
            return;
        for (UINT i = 0; i < count; ++i)
        {
            if (items[i].Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION || items[i].Flags != D3D12_RESOURCE_BARRIER_FLAG_NONE)
                continue;
            const auto& t = items[i].Transition;
            if (t.StateBefore == D3D12_RESOURCE_STATE_PRESENT && t.StateAfter == D3D12_RESOURCE_STATE_RENDER_TARGET)
            {
                std::lock_guard lock(mutex);
                if (std::find(std::begin(buffers), std::end(buffers), t.pResource) != std::end(buffers))
                    passes[list].composite = true;
            }
            if (t.StateBefore != D3D12_RESOURCE_STATE_RENDER_TARGET)
                continue;
            if (t.StateAfter == D3D12_RESOURCE_STATE_PRESENT)
            {
                std::lock_guard lock(mutex);
                if (std::find(std::begin(buffers), std::end(buffers), t.pResource) != std::end(buffers))
                    passes[list].present = true;
            }
            else if (t.StateAfter == D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE)
            {
                const auto desc = t.pResource->GetDesc();
                if ((desc.Format != DXGI_FORMAT_R8G8B8A8_TYPELESS && desc.Format != DXGI_FORMAT_B8G8R8A8_TYPELESS) ||
                    desc.MipLevels != 1 || desc.DepthOrArraySize != 1 || desc.SampleDesc.Count != 1)
                    continue;
                std::lock_guard lock(mutex);
                if (desc.Width != width || desc.Height != height)
                    continue;
                auto& pass = passes[list];
                if (desc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS)
                    pass.rgba = t.pResource;
                else
                    pass.bgra = t.pResource;
            }
        }
    }

    HRESULT STDMETHODCALLTYPE Reset(ID3D12GraphicsCommandList* list, ID3D12CommandAllocator* allocator, ID3D12PipelineState* state)
    {
        if (Rain::active && !drawing)
        {
            std::lock_guard lock(mutex);
            passes.erase(list);
        }
        return reset.unsafe_call<HRESULT>(list, allocator, state);
    }

    void STDMETHODCALLTYPE Execute(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists)
    {
        if (!Rain::active || drawing || queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT)
            return execute.unsafe_call(queue, count, lists);

        bool presents = false;
        UINT split = count;
        ID3D12Resource* scene = nullptr;
        {
            std::lock_guard lock(mutex);
            for (UINT i = 0; i < count; ++i)
            {
                auto it = passes.find(lists[i]);
                if (it == passes.end())
                    continue;
                const auto& pass = it->second;
                if (!scene && pass.composite && (pass.rgba || pass.bgra))
                {
                    split = i;
                    scene = pass.rgba ? pass.rgba : pass.bgra;
                }
                if (it->second.present)
                {
                    presents = true;
                    break;
                }
            }
        }
        if (!presents || !scene)
            return execute.unsafe_call(queue, count, lists);

        // The first back buffer pass samples the resolved BGRA picture in
        // free roam. With the resolve in that pass it reads the RGBA scene
        // alongside BGRA history. Both paths draw the interface afterwards.
        if (split)
            execute.unsafe_call(queue, split, lists);
        drawing = true;
        if (Xrd::IsActive() || Xrd::Init(Xrd::RENDERER_D3D12, queue))
            Rain::Draw(scene);
        drawing = false;
        execute.unsafe_call(queue, count - split, lists + split);
    }

    void Clear()
    {
        std::lock_guard lock(mutex);
        passes.clear();
        std::fill(std::begin(buffers), std::end(buffers), nullptr);
    }

    void NextFrame(IDXGISwapChain* chain)
    {
        if (!Rain::active)
            return;

        std::lock_guard lock(mutex);
        passes.clear();
        if (buffers[0])
            return;

        DXGI_SWAP_CHAIN_DESC desc = {};
        if (FAILED(chain->GetDesc(&desc)))
            return;
        width = desc.BufferDesc.Width;
        height = desc.BufferDesc.Height;
        for (UINT i = 0; i < desc.BufferCount && i < std::size(buffers); ++i)
        {
            ComPtr<ID3D12Resource> buffer;
            if (SUCCEEDED(chain->GetBuffer(i, IID_PPV_ARGS(&buffer))))
                buffers[i] = buffer.Get();
        }
    }
}

namespace DX11
{
    // The composite pass takes the resolved BGRA picture in slot 0 or the
    // RGBA scene in slot 2 when it resolves the image itself. The separate
    // interface pass also samples a full-size BGRA texture, in slot 1.
    struct Pass
    {
        bool output = false;
        ComPtr<ID3D11Texture2D> scene;
    };
    std::mutex mutex;
    std::unordered_map<ID3D11DeviceContext*, Pass> recording;
    std::unordered_map<ID3D11CommandList*, ComPtr<ID3D11Texture2D>> pending;
    ID3D11Resource* buffer = nullptr;
    UINT width = 0, height = 0;
    SafetyHookInline targets, resources, finish, execute;

    void STDMETHODCALLTYPE Targets(ID3D11DeviceContext* context, UINT count, ID3D11RenderTargetView* const* views, ID3D11DepthStencilView* depth)
    {
        targets.unsafe_call(context, count, views, depth);
        if (!Rain::active)
            return;
        ComPtr<ID3D11Resource> resource;
        if (count && views && views[0])
            views[0]->GetResource(&resource);
        std::lock_guard lock(mutex);
        recording[context].output = buffer && resource.Get() == buffer;
    }

    void STDMETHODCALLTYPE Resources(ID3D11DeviceContext* context, UINT slot, UINT count, ID3D11ShaderResourceView* const* views)
    {
        resources.unsafe_call(context, slot, count, views);
        if (!Rain::active || !views)
            return;
        std::lock_guard lock(mutex);
        auto it = recording.find(context);
        if (it == recording.end() || !it->second.output || it->second.scene)
            return;

        for (UINT i = 0; i < count; ++i)
        {
            if (!views[i] || (slot + i != 0 && slot + i != 2))
                continue;
            ComPtr<ID3D11Resource> resource;
            views[i]->GetResource(&resource);
            ComPtr<ID3D11Texture2D> texture;
            if (FAILED(resource.As(&texture)))
                continue;
            D3D11_TEXTURE2D_DESC desc = {};
            texture->GetDesc(&desc);
            const auto format = slot + i == 0 ? DXGI_FORMAT_B8G8R8A8_TYPELESS : DXGI_FORMAT_R8G8B8A8_TYPELESS;
            if (desc.Format == format && desc.Width == width && desc.Height == height &&
                desc.ArraySize == 1 && desc.SampleDesc.Count == 1 && (desc.BindFlags & D3D11_BIND_RENDER_TARGET))
            {
                it->second.scene = std::move(texture);
                break;
            }
        }
    }

    HRESULT STDMETHODCALLTYPE Finish(ID3D11DeviceContext* context, BOOL restore, ID3D11CommandList** list)
    {
        const auto hr = finish.unsafe_call<HRESULT>(context, restore, list);
        if (Rain::active && SUCCEEDED(hr) && list && *list)
        {
            std::lock_guard lock(mutex);
            auto pass = recording.extract(context);
            if (pass && pass.mapped().scene)
                pending[*list] = std::move(pass.mapped().scene);
            else
                pending.erase(*list);
        }
        return hr;
    }

    void STDMETHODCALLTYPE Execute(ID3D11DeviceContext* context, ID3D11CommandList* list, BOOL restore)
    {
        if (Rain::active)
        {
            ComPtr<ID3D11Texture2D> scene;
            {
                std::lock_guard lock(mutex);
                if (auto entry = pending.extract(list))
                    scene = std::move(entry.mapped());
            }
            if (scene && Xrd::IsActive())
            {
                ComPtr<ID3D11Device> device;
                context->GetDevice(&device);
                ComPtr<ID3D11RenderTargetView> view;
                D3D11_RENDER_TARGET_VIEW_DESC desc = {};
                desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
                D3D11_TEXTURE2D_DESC texture = {};
                scene->GetDesc(&texture);
                desc.Format = texture.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
                if (SUCCEEDED(device->CreateRenderTargetView(scene.Get(), &desc, &view)))
                    Rain::Draw(view.Get());
            }
        }
        execute.unsafe_call(context, list, restore);
    }

    void Clear()
    {
        std::lock_guard lock(mutex);
        recording.clear();
        pending.clear();
        buffer = nullptr;
    }

    void NextFrame(IDXGISwapChain* chain)
    {
        if (!Rain::active)
        {
            if (buffer)
                Clear();
            return;
        }

        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&texture))))
            return;
        if (!targets)
        {
            ComPtr<ID3D11Device> device;
            texture->GetDevice(&device);
            ComPtr<ID3D11DeviceContext> deferred, immediate;
            device->GetImmediateContext(&immediate);
            if (FAILED(device->CreateDeferredContext(0, &deferred)))
                return;
            auto table = *reinterpret_cast<void***>(deferred.Get());
            targets = safetyhook::create_inline(table[33], Targets);
            resources = safetyhook::create_inline(table[8], Resources);
            finish = safetyhook::create_inline(table[114], Finish);
            execute = safetyhook::create_inline((*reinterpret_cast<void***>(immediate.Get()))[58], Execute);
        }
        D3D11_TEXTURE2D_DESC desc = {};
        texture->GetDesc(&desc);
        Xrd::Init(Xrd::RENDERER_D3D11, chain);
        std::lock_guard lock(mutex);
        buffer = texture.Get();
        width = desc.Width;
        height = desc.Height;
    }
}

namespace Frame
{
    SafetyHookInline present, resize;
    bool dx11 = false;

    HRESULT STDMETHODCALLTYPE Present(IDXGISwapChain* chain, UINT interval, UINT flags)
    {
        if (!(flags & DXGI_PRESENT_TEST))
        {
            Rain::NextFrame();
            if (dx11)
                DX11::NextFrame(chain);
            else
                DX12::NextFrame(chain);
        }
        return present.call<HRESULT>(chain, interval, flags);
    }

    HRESULT STDMETHODCALLTYPE Resize(IDXGISwapChain* chain, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags)
    {
        Rain::active = false;
        if (dx11)
            DX11::Clear();
        else
            DX12::Clear();
        WaterDrops::Reset();
        Xrd::Shutdown();
        return resize.call<HRESULT>(chain, count, width, height, format, flags);
    }

    // The engine creates its swap chain before the first world update. A small
    // private chain gives us the DXGI entry points without touching its window.
    void Hook()
    {
        dx11 = Game::Module() == GetModuleHandleW(L"DuniaDemo_clang_64_dx11.dll");
        ComPtr<IDXGIFactory4> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
            return;

        ComPtr<ID3D11Device> device11;
        ComPtr<ID3D12Device> device12;
        ComPtr<ID3D12CommandQueue> queue;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        if (dx11)
        {
            if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                D3D11_SDK_VERSION, &device11, nullptr, nullptr)))
                return;
        }
        else
        {
            D3D12_COMMAND_QUEUE_DESC desc = {};
            if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device12))) ||
                FAILED(device12->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue))) ||
                FAILED(device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) ||
                FAILED(device12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))))
                return;
        }

        HWND window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window)
            return;
        DXGI_SWAP_CHAIN_DESC1 desc = {};
        desc.Width = 64;
        desc.Height = 64;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        ComPtr<IDXGISwapChain1> chain;
        IUnknown* source = dx11 ? static_cast<IUnknown*>(device11.Get()) : static_cast<IUnknown*>(queue.Get());
        if (SUCCEEDED(factory->CreateSwapChainForHwnd(source, window, &desc, nullptr, nullptr, &chain)))
        {
            if (!dx11)
            {
                auto table = *reinterpret_cast<void***>(list.Get());
                DX12::reset = safetyhook::create_inline(table[10], DX12::Reset);
                DX12::barriers = safetyhook::create_inline(table[26], DX12::Barriers);
                DX12::execute = safetyhook::create_inline((*reinterpret_cast<void***>(queue.Get()))[10], DX12::Execute);
            }
            auto table = *reinterpret_cast<void***>(chain.Get());
            resize = safetyhook::create_inline(table[13], Resize);
            present = safetyhook::create_inline(table[8], Present);
        }
        chain.Reset();
        DestroyWindow(window);
    }
}

void Init()
{
    WaterDrops::ReadSettings();
    WaterDrops::ms_rainIntensity = 0.0f;

    // The renderer receives the weather blend after the interior checks.
    auto pattern = Game::Pattern("F3 0F 11 B3 88 04 00 00");
    static auto RainHook = safetyhook::create_mid(pattern.get_first(), [](SafetyHookContext& ctx)
    {
        const float rain = ctx.xmm6.f32[0];
        Rain::weather = std::isfinite(rain) ? std::clamp(rain, 0.0f, 1.0f) : 0.0f;
    });

    // Both character wetness call sites use the same rain map.
    pattern = Game::Pattern("48 8D 4C 24 30 48 8D 54 24 2F E8 ? ? ? ? 84 C0 74 07 8A 44 24 2F 88 46 60");
    Game::IsRainOccluded = reinterpret_cast<bool(*)(const float*, bool*)>(injector::GetBranchDestination(pattern.get_first(10)).as_int());

    // CRainManager::Update has just read the camera position and forward vector.
    pattern = Game::Pattern("48 8D 54 24 68 4C 8D 84 24 88 00 00 00 4C 8D 4C 24 78 4C 89 F1 E8 ? ? ? ? F3 44 0F 10 4C 24 68");
    static auto CameraHook = safetyhook::create_mid(pattern.get_first(26), Rain::UpdateCamera);

    Frame::Hook();
}

extern "C" __declspec(dllexport) void InitializeASI()
{
    std::call_once(CallbackHandler::flag, []()
    {
        RegisterOldPluginCheck();
        if (!Game::Module())
            return;

        // Wait until the engine has loaded the weather code.
        CallbackHandler::RegisterCallbackAtGetSystemTimeAsFileTime([]()
        {
            std::thread(Init).detach();
        }, Game::Pattern("F3 0F 11 B3 88 04 00 00"));
    });
}

BOOL APIENTRY DllMain(HMODULE /*hModule*/, DWORD reason, LPVOID /*lpReserved*/)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        if (!IsUALPresent())
            InitializeASI();
    }
    return TRUE;
}
