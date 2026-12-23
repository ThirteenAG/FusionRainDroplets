// Direct3D 11, the API this game uses
#define XRD_ENABLE_D3D11
#include "xrd/xrd.h"
#include <mutex>
#include <unordered_set>
#include <atomic>
#include <thread>
#include <safetyhook.hpp>

#define FUSIONDXHOOK_INCLUDE_D3D11    1
#define FUSIONDXHOOK_USE_SAFETYHOOK   0
#include "FusionDxHook.h"

// Watch Dogs 2. The engine lives in Disrupt_64.dll, whose code is unpacked after the game starts. The rain renderer
// of the game says how hard it rains and where the camera is and looks, the map of what keeps the rain off that the
// game keeps around the camera says whether the lens is under a roof.
//
// The game records its frame on deferred contexts and runs the command lists on the immediate one. The picture of the
// world is put into the back buffer by a list of its own, without a depth buffer; the HUD, the phone and the menus
// follow in another list. The drops are drawn right after the list of the world has run, so they lie under all of it.

namespace Game
{
    HMODULE Module()
    {
        static auto module = GetModuleHandleW(L"Disrupt_64.dll");
        return module;
    }

    hook::pattern Pattern(std::string_view bytes)
    {
        return hook::module_pattern(Module(), bytes);
    }

    // SceneRendererFacade::SampleRainOccluder: whether a place is inside the map of the rain cover around the camera,
    // and whether anything over it keeps the rain off. The sound of the rain on the player is made quieter by it.
    bool (*SampleRainOccluder)(const float* position, bool* occluded) = nullptr;
}

// What the rain renderer of the game had in its last update, which it makes once a frame while the world runs. The
// camera is only looked at while it rains.
namespace Rain
{
    std::mutex mutex;
    float intensity = 0.0f;
    RwV3d pos = {};
    RwV3d at = { 0.0f, 1.0f, 0.0f };
    float cover = 0.0f;
    uint32_t updates = 0;

    // The rain is sampled this much over the camera. A single sample of the map flickers at the edge of a roof, so
    // what the lens gets is how many of the last samples were covered.
    constexpr float SampleHeight = 0.5f;
    constexpr float CoverRate = 0.1f;

    // The rain renderer stops with the world: in the pause menu, the map and the loading screens
    constexpr int FramesToPause = 10;
}

// The lists of the frame that put the picture of the world into the back buffer
namespace Frame
{
    std::mutex mutex;
    ID3D11DeviceContext* immediate = nullptr;
    // only compared with, the swap chain keeps it
    ID3D11Resource* backBuffer = nullptr;
    // deferred contexts that have drawn the world into the back buffer since they last finished a list
    std::unordered_set<ID3D11DeviceContext*> sceneContexts;
    std::unordered_set<ID3D11CommandList*> sceneLists;
    // Nothing is looked at while there is neither rain, of the game or of the settings, nor a drop
    std::atomic<bool> active = false;

    SafetyHookInline setRenderTargets = {};
    SafetyHookInline finishCommandList = {};
    SafetyHookInline executeCommandList = {};

    void DrawAfterScene();

    void STDMETHODCALLTYPE OMSetRenderTargets(ID3D11DeviceContext* context, UINT count, ID3D11RenderTargetView* const* views, ID3D11DepthStencilView* depth)
    {
        setRenderTargets.stdcall(context, count, views, depth);
        if (!active || context == immediate || depth || !count || !views || !views[0])
            return;

        ID3D11Resource* resource = nullptr;
        views[0]->GetResource(&resource);
        resource->Release();
        std::lock_guard lock(mutex);
        if (resource == backBuffer)
            sceneContexts.insert(context);
    }

    HRESULT STDMETHODCALLTYPE FinishCommandList(ID3D11DeviceContext* context, BOOL restoreState, ID3D11CommandList** list)
    {
        const HRESULT result = finishCommandList.stdcall<HRESULT>(context, restoreState, list);
        if (FAILED(result) || !list || !*list)
            return result;

        // a list that is let go of can come back with the same address
        std::lock_guard lock(mutex);
        if (sceneContexts.erase(context))
            sceneLists.insert(*list);
        else if (!sceneLists.empty())
            sceneLists.erase(*list);
        return result;
    }

    void STDMETHODCALLTYPE ExecuteCommandList(ID3D11DeviceContext* context, ID3D11CommandList* list, BOOL restoreState)
    {
        executeCommandList.stdcall(context, list, restoreState);
        if (context != immediate)
            return;
        {
            std::lock_guard lock(mutex);
            if (sceneLists.empty() || !sceneLists.erase(list))
                return;
        }
        DrawAfterScene();
    }

    void Hook(IDXGISwapChain* swapChain)
    {
        ID3D11Device* device = nullptr;
        swapChain->GetDevice(__uuidof(ID3D11Device), (void**)&device);
        device->GetImmediateContext(&immediate);
        immediate->Release();

        // Every context has a table of its own, the functions behind them are the same for all deferred contexts
        ID3D11DeviceContext* deferred = nullptr;
        device->CreateDeferredContext(0, &deferred);
        device->Release();
        auto deferredTable = *reinterpret_cast<void***>(deferred);
        auto immediateTable = *reinterpret_cast<void***>(immediate);
        setRenderTargets = safetyhook::create_inline(deferredTable[33], OMSetRenderTargets);
        finishCommandList = safetyhook::create_inline(deferredTable[114], FinishCommandList);
        executeCommandList = safetyhook::create_inline(immediateTable[58], ExecuteCommandList);
        deferred->Release();
    }
}

static void DrawDroplets()
{
    static uint32_t lastUpdates = 0;
    static int framesWithoutUpdate = 0;
    {
        std::lock_guard lock(Rain::mutex);
        if (Rain::updates != lastUpdates)
            framesWithoutUpdate = 0;
        else if (framesWithoutUpdate < Rain::FramesToPause)
            framesWithoutUpdate++;
        lastUpdates = Rain::updates;

        // The world has z up. The camera does not roll, its right is level; the effect takes right as pointing to
        // the left of the screen.
        const RwV3d at = Rain::at;
        RwV3d right = { at.y, -at.x, 0.0f };
        const float length = sqrtf(right.x * right.x + right.y * right.y);
        if (length > 0.0001f)
            right = { right.x / length, right.y / length, 0.0f };
        else
            right = { 1.0f, 0.0f, 0.0f };
        const RwV3d up = { right.y * at.z - right.z * at.y, right.z * at.x - right.x * at.z, right.x * at.y - right.y * at.x };
        WaterDrops::right = { -right.x, -right.y, -right.z };
        WaterDrops::at = at;
        WaterDrops::up = up;
        WaterDrops::pos = Rain::pos;
        WaterDrops::ms_rainIntensity = Rain::cover > 0.5f ? 0.0f : Rain::intensity;
    }
    // what is on the lens stays as it is until the world goes on
    WaterDrops::isPaused = framesWithoutUpdate >= Rain::FramesToPause;

    WaterDrops::Process();
    WaterDrops::Render();
}

void Frame::DrawAfterScene()
{
    Xrd::SetCommandContext(nullptr);
    DrawDroplets();
}

void Init()
{
    WaterDrops::ReadSettings();
    WaterDrops::ms_rainIntensity = 0.0f;

    // CRainManager::Update: the rain of the frame, out of the parameters the renderer has from the weather
    auto pattern = Game::Pattern("F3 0F 10 90 20 04 00 00 F3 0F 10 81 98 00 00 00");
    static auto RainHook = safetyhook::create_mid(pattern.get_first(), [](SafetyHookContext& ctx)
    {
        auto rain = reinterpret_cast<float*>(ctx.rax + 0x420);
        std::lock_guard lock(Rain::mutex);
        Rain::intensity = std::isfinite(*rain) ? std::clamp(*rain, 0.0f, 1.0f) : 0.0f;
        Rain::updates++;
    });

    #ifdef DEBUG
    // The rain of the environment manager, out of the weather it blends, before the renderer and the sound get it:
    // it rains as hard as it can in every weather
    pattern = Game::Pattern("48 89 E0 48 89 58 10 48 89 68 18 48 89 70 20 57 48 83 EC 50 F3 0F 10 81 ? ? ? ? 0F 29 70 E8 40 88 D5");
    static auto rainOffset = *pattern.get_first<uint32_t>(24);
    static auto WeatherRainHook = safetyhook::create_mid(pattern.get_first(), [](SafetyHookContext& ctx)
    {
        *reinterpret_cast<float*>(ctx.rcx + rainOffset) = 1.0f;
    });
    #endif

    pattern = Game::Pattern("48 89 5C 24 08 57 48 83 EC 20 48 89 CF 48 8B 0D ? ? ? ? 48 89 D3 48 85 C9 74 27 48 8B 49 28 E8");
    Game::SampleRainOccluder = pattern.get_first<bool(const float*, bool*)>();

    // ... and then, while it rains, the camera the rain is drawn around: where it is and where it looks
    pattern = Game::Pattern("E8 ? ? ? ? 48 8B 46 48 48 89 F1 F3 44 0F 10 5C 24 40");
    static auto CameraHook = safetyhook::create_mid(pattern.get_first(5), [](SafetyHookContext& ctx)
    {
        if (!Frame::active)
            return;
        auto pos = reinterpret_cast<const float*>(ctx.rsp + 0x30);
        auto at = reinterpret_cast<const float*>(ctx.rbp - 0x79);
        alignas(16) float sample[4] = { pos[0], pos[1], pos[2] + Rain::SampleHeight, 0.0f };
        #ifdef DEBUG
        // F9 moves the place the cover is looked up at: down into what is under the camera, then up into the open sky
        static constexpr float coverOffsets[] = { 0.0f, -4.0f, -8.0f, 60.0f };
        static size_t coverOffset = 0;
        static bool f9 = false;
        const bool f9Now = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
        if (f9Now && !f9)
            coverOffset = (coverOffset + 1) % std::size(coverOffsets);
        f9 = f9Now;
        sample[2] += coverOffsets[coverOffset];
        #endif
        bool occluded = false;
        const bool inMap = Game::SampleRainOccluder(sample, &occluded);

        std::lock_guard lock(Rain::mutex);
        Rain::pos = { pos[0], pos[1], pos[2] };
        Rain::at = { at[0], at[1], at[2] };
        Rain::cover += ((inMap && occluded ? 1.0f : 0.0f) - Rain::cover) * Rain::CoverRate;
    });

    FusionDxHook::Init();

    // The present of the frame the game makes itself, with the swap chain in rcx
    pattern = Game::Pattern("48 8B 01 41 0F 95 D0 FF 50 40 89 C1 89 C3");
    static auto PresentHook = safetyhook::create_mid(pattern.get_first(7), [](SafetyHookContext& ctx)
    {
        auto swapChain = reinterpret_cast<IDXGISwapChain*>(ctx.rcx);
        {
            std::lock_guard lock(Rain::mutex);
            Frame::active = Rain::intensity > 0.0f || (WaterDrops::bEnabled && WaterDrops::bForceRain) || WaterDrops::ms_settingsChanged ||
                WaterDrops::ms_numDrops > 0 || WaterDrops::ms_numDropsMoving > 0;
        }
        if (!Frame::active)
            return;

        // the lists of the game are only looked into once it has rained
        static bool hooked = false;
        if (!hooked)
        {
            Frame::Hook(swapChain);
            hooked = true;
        }
        Xrd::Init(Xrd::RENDERER_D3D11, swapChain);

        ID3D11Resource* backBuffer = nullptr;
        swapChain->GetBuffer(0, __uuidof(ID3D11Resource), (void**)&backBuffer);
        backBuffer->Release();
        std::lock_guard lock(Frame::mutex);
        Frame::backBuffer = backBuffer;
    });

    FusionDxHook::D3D11::onShutdownEvent += []()
    {
        // the device is gone, nothing of the backend may be handed back to it
        Xrd::Detach();
        WaterDrops::Shutdown();
        Xrd::Shutdown();
    };
}

extern "C" __declspec(dllexport) void InitializeASI()
{
    std::call_once(CallbackHandler::flag, []()
    {
        RegisterOldPluginCheck();
        // The code of the engine is unpacked when it loads: CRainManager::Update. The searches and the hooks are done
        // on a thread of their own, the start of the game checks the signatures of its modules within a few seconds
        // and nothing of this is needed before there is a world that can rain.
        CallbackHandler::RegisterCallbackAtGetSystemTimeAsFileTime([]()
        {
            std::thread(Init).detach();
        }, Game::Pattern("F3 0F 10 90 20 04 00 00 F3 0F 10 81 98 00 00 00"));
    });
}

BOOL APIENTRY DllMain(HMODULE /*hModule*/, DWORD reason, LPVOID /*lpReserved*/)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        if (!IsUALPresent()) { InitializeASI(); }
    }
    return TRUE;
}
