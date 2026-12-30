// Direct3D 11, the API this game uses
#define XRD_ENABLE_D3D11
#include "xrd/xrd.h"
#include <mutex>
#include <thread>
#include <vector>
#include <utility>
#include <d3d11_4.h>

#define FUSIONDXHOOK_INCLUDE_D3D11    1
#define FUSIONDXHOOK_USE_SAFETYHOOK   1
#include "FusionDxHook.h"

// Watch Dogs. The engine lives in Disrupt_b64.dll, whose code is unpacked when it loads and can't be changed while
// the game runs; only its data is read here. The environment manager says how hard it rains, the camera of the
// first player says where the lens is and where it looks, the map of what keeps the rain off that the game keeps
// around the camera says whether the lens is under a roof, and the clock of the game says whether the world runs.
//
// The engine draws its whole frame on the immediate context. The world is finished in a target as big as the screen,
// where the effects of the screen, the depth of field of the cutscenes among them, are done as well; the HUD pass then
// puts the world into a second target with its first draw and draws the HUD, the subtitles, the phone and the menus
// over it, and the last pass copies the second target into the back buffer. Where that first draw comes differs: in
// the cutscenes it comes before the depth buffer is cleared for the HUD, in the game after. The drops are drawn into
// the second target right after that first draw, so they are on the finished world and under all of the HUD.

namespace Game
{
    HMODULE Module()
    {
        static auto module = GetModuleHandleW(L"Disrupt_b64.dll");
        return module;
    }

    hook::pattern Pattern(std::string_view bytes)
    {
        return hook::module_pattern(Module(), bytes);
    }

    // The address a rip relative operand points to, p being where its four bytes are and the instruction ending
    // right after them.
    template <typename T>
    T* Relative(uint8_t* p)
    {
        return reinterpret_cast<T*>(p + 4 + *reinterpret_cast<int32_t*>(p));
    }
}

namespace EnvironmentManager
{
    // CEnvironmentManager: the rain of the weather, from 0 to 1, which it works out every tick
    GameRef<uint8_t*> ms_instance;
    constexpr ptrdiff_t Rain = 0x264;
    #ifdef DEBUG
    // The weathers it blends, each with the rain it brings
    constexpr ptrdiff_t Weathers = 0x300;
    constexpr ptrdiff_t WeatherCount = 0x308;
    constexpr ptrdiff_t WeatherSize = 0x50;
    constexpr ptrdiff_t WeatherRain = 0x0C;
    #endif
}

namespace Timer
{
    // CTimer: the time of the game, which stands still while the game is paused
    GameRef<uint8_t*> ms_instance;
    constexpr ptrdiff_t GameTime = 0x38;
}

namespace Terminal
{
    // The terminals of the players, the first one is the one on the screen. Its camera manager has a camera of the
    // game and one of the cinematics, and the one the frame is drawn with; the world matrix of a camera entity is
    // four rows of four floats: right, forward, up and its place. The world has z up.
    struct Array
    {
        uint8_t** data;
        uint32_t size;
    };

    GameRef<Array*> ms_terminals;
    constexpr ptrdiff_t TerminalData = 0x08;
    constexpr ptrdiff_t CameraManager = 0xD0;
    constexpr ptrdiff_t ManagerActiveCamera = 0x08;
    constexpr uint32_t NoCamera = 2;
    constexpr ptrdiff_t ManagerCameras = 0x10;
    constexpr ptrdiff_t CameraSize = 0x18;
    constexpr ptrdiff_t CameraSet = 0x00;
    constexpr ptrdiff_t CameraProxy = 0x08;
    constexpr ptrdiff_t ProxyEntity = 0x08;
    constexpr ptrdiff_t EntityFlags = 0x60;
    constexpr uint32_t EntityOff = 0x08;
    constexpr ptrdiff_t EntityMatrix = 0x20;

    // CCameraManager::GetActiveCamera: the camera the frame is drawn with, in the cinematics too
    const float* CameraMatrix()
    {
        auto terminals = ms_terminals.get();
        if (!terminals || terminals->size == 0 || !terminals->data[0])
            return nullptr;
        auto data = *reinterpret_cast<uint8_t**>(terminals->data[0] + TerminalData);
        auto manager = data + CameraManager;
        const auto active = *reinterpret_cast<uint32_t*>(manager + ManagerActiveCamera);
        if (active >= NoCamera)
            return nullptr;
        auto camera = manager + ManagerCameras + active * CameraSize;
        if (!*(camera + CameraSet))
            return nullptr;
        auto proxy = *reinterpret_cast<uint8_t**>(camera + CameraProxy);
        auto entity = *reinterpret_cast<uint8_t**>(proxy + ProxyEntity);
        if (!entity || (*reinterpret_cast<uint32_t*>(entity + EntityFlags) & EntityOff))
            return nullptr;
        return reinterpret_cast<const float*>(entity + EntityMatrix);
    }
}

namespace SceneRendererFacade
{
    // SampleRainOccluder: whether a place is inside the map of the rain cover around the camera, and whether anything
    // over it keeps the rain off. The sound of the rain on the player is made quieter by it.
    bool (*SampleRainOccluder)(const float* position, bool* occluded) = nullptr;
}

namespace Rain
{
    // The rain is sampled this much over the camera. A single sample of the map flickers at the edge of a roof, so
    // what the lens gets is how many of the last samples were covered.
    constexpr float SampleHeight = 0.5f;
    constexpr float CoverRate = 0.1f;
    float cover = 0.0f;
}

static void UpdateDroplets()
{
    // the clock of the game stops in the pause menu, the map and the loading screens: what is on the lens stays as
    // it is until the world goes on
    static double lastTime = 0.0;
    const double time = *reinterpret_cast<double*>(Timer::ms_instance.get() + Timer::GameTime);
    WaterDrops::isPaused = time == lastTime;
    lastTime = time;

    float rain = 0.0f;
    if (auto environment = EnvironmentManager::ms_instance.get())
    {
        #ifdef DEBUG
        // every weather brings as much rain as it can, the next tick of the game works it out
        auto weathers = *reinterpret_cast<uint8_t**>(environment + EnvironmentManager::Weathers);
        const auto count = *reinterpret_cast<uint32_t*>(environment + EnvironmentManager::WeatherCount);
        for (uint32_t i = 0; i < count; i++)
            *reinterpret_cast<float*>(weathers + i * EnvironmentManager::WeatherSize + EnvironmentManager::WeatherRain) = 1.0f;
        #endif
        rain = *reinterpret_cast<float*>(environment + EnvironmentManager::Rain);
    }
    rain = std::isfinite(rain) ? std::clamp(rain, 0.0f, 1.0f) : 0.0f;

    // The camera is only looked at while it rains, in the weather or by the settings. Without a camera there is no
    // world, and the settings bring no drops onto the menus.
    const bool forced = WaterDrops::bEnabled && WaterDrops::bForceRain;
    const float* m = rain > 0.0f || forced ? Terminal::CameraMatrix() : nullptr;
    if (!m)
    {
        WaterDrops::isPaused |= forced;
        WaterDrops::ms_rainIntensity = 0.0f;
        return;
    }

    alignas(16) const float sample[4] = { m[12], m[13], m[14] + Rain::SampleHeight, 0.0f };
    bool occluded = false;
    const bool inMap = SceneRendererFacade::SampleRainOccluder(sample, &occluded);
    if (!WaterDrops::isPaused)
        Rain::cover += ((inMap && occluded ? 1.0f : 0.0f) - Rain::cover) * Rain::CoverRate;

    // The effect takes right as pointing to the left of the screen
    WaterDrops::right = { -m[0], -m[1], -m[2] };
    WaterDrops::at = { m[4], m[5], m[6] };
    WaterDrops::up = { m[8], m[9], m[10] };
    WaterDrops::pos = { m[12], m[13], m[14] };
    WaterDrops::ms_rainIntensity = Rain::cover > 0.5f ? 0.0f : rain;
}

// The targets of the end of the frame
namespace Frame
{
    ID3D11DeviceContext* immediate = nullptr;
    // only compared with, the swap chain keeps it
    ID3D11Resource* backBuffer = nullptr;
    // The target that was bound right before the back buffer in the last frame, the one the HUD is drawn into, and
    // the target bound now; only compared with
    ID3D11Resource* hudTarget = nullptr;
    ID3D11Resource* boundTarget = nullptr;
    // the view the HUD target is bound with, while it is bound
    ID3D11RenderTargetView* hudView = nullptr;
    bool drawn = false;

    // The table of the immediate context as the runtime made it, and a copy of it with the three calls below in it.
    // The context is given the copy only while there is rain or a drop, a dry frame runs the calls of the runtime.
    void** runtimeTable = nullptr;
    std::vector<void*> table;
    using SetRenderTargetsFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*);
    using DrawFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
    using DrawIndexedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
    SetRenderTargetsFn setRenderTargets = nullptr;
    DrawFn draw = nullptr;
    DrawIndexedFn drawIndexed = nullptr;

    void Draw(ID3D11RenderTargetView* view)
    {
        Xrd::RenderTarget target{};
        target.resource = view;
        Xrd::SetCommandContext(nullptr);
        Xrd::SetTarget(&target);
        Xrd::SetTargetState(Xrd::TARGET_STATE_RENDER_TARGET);
        WaterDrops::Process();
        WaterDrops::Render();
        Xrd::SetTarget(nullptr);
        Xrd::SetTargetState(Xrd::TARGET_STATE_PRESENT);
    }

    // The first draw into the HUD target puts the world into it
    void AfterDraw()
    {
        if (!drawn && hudView)
        {
            drawn = true;
            Draw(hudView);
        }
    }

    void STDMETHODCALLTYPE OMSetRenderTargets(ID3D11DeviceContext* context, UINT count, ID3D11RenderTargetView* const* views, ID3D11DepthStencilView* depth)
    {
        ID3D11RenderTargetView* view = count && views ? views[0] : nullptr;
        ID3D11Resource* resource = nullptr;
        if (view)
        {
            view->GetResource(&resource);
            resource->Release();
        }
        // An overlay binds the back buffer once more, over the one of the game: that one says nothing about the HUD
        if (resource && resource == backBuffer && boundTarget && boundTarget != backBuffer)
            hudTarget = boundTarget;
        boundTarget = resource;
        hudView = resource && resource == hudTarget ? view : nullptr;
        setRenderTargets(context, count, views, depth);
    }

    void STDMETHODCALLTYPE OnDraw(ID3D11DeviceContext* context, UINT vertexCount, UINT startVertex)
    {
        draw(context, vertexCount, startVertex);
        AfterDraw();
    }

    void STDMETHODCALLTYPE OnDrawIndexed(ID3D11DeviceContext* context, UINT indexCount, UINT startIndex, INT baseVertex)
    {
        drawIndexed(context, indexCount, startIndex, baseVertex);
        AfterDraw();
    }

    // How many calls the table of the context has: the newest interface the same object answers for says it
    size_t TableSize(ID3D11DeviceContext* context)
    {
        const std::pair<IID, size_t> interfaces[] =
        {
            { __uuidof(ID3D11DeviceContext4), 149 },
            { __uuidof(ID3D11DeviceContext3), 147 },
            { __uuidof(ID3D11DeviceContext2), 144 },
            { __uuidof(ID3D11DeviceContext1), 134 },
        };
        for (const auto& [iid, size] : interfaces)
        {
            IUnknown* newer = nullptr;
            if (SUCCEEDED(context->QueryInterface(iid, (void**)&newer)))
            {
                newer->Release();
                if (newer == context)
                    return size;
            }
        }
        return 115;
    }

    void Create(IDXGISwapChain* swapChain)
    {
        ID3D11Device* device = nullptr;
        swapChain->GetDevice(__uuidof(ID3D11Device), (void**)&device);
        device->GetImmediateContext(&immediate);
        immediate->Release();
        device->Release();

        runtimeTable = *reinterpret_cast<void***>(immediate);
        table.assign(runtimeTable, runtimeTable + TableSize(immediate));
        drawIndexed = reinterpret_cast<DrawIndexedFn>(table[12]);
        draw = reinterpret_cast<DrawFn>(table[13]);
        setRenderTargets = reinterpret_cast<SetRenderTargetsFn>(table[33]);
        table[12] = reinterpret_cast<void*>(&OnDrawIndexed);
        table[13] = reinterpret_cast<void*>(&OnDraw);
        table[33] = reinterpret_cast<void*>(&OMSetRenderTargets);
    }

    // Called on the thread that presents, the one the engine draws on
    void Attach(bool on)
    {
        auto& current = *reinterpret_cast<void***>(immediate);
        if (on && current == runtimeTable)
        {
            hudTarget = nullptr;
            boundTarget = nullptr;
            hudView = nullptr;
            current = table.data();
        }
        else if (!on && current == table.data())
        {
            hudView = nullptr;
            current = runtimeTable;
        }
    }
}

void Init()
{
    WaterDrops::ReadSettings();
    WaterDrops::ms_rainIntensity = 0.0f;

    // CEnvironmentManager::IsEnabled
    auto pattern = Game::Pattern("48 8B 05 ? ? ? ? 48 85 C0 74 08 0F B6 80 70 04 00 00 C3");
    EnvironmentManager::ms_instance.SetAddress(Game::Relative<uint8_t*>(pattern.get_first<uint8_t>(3)));


    // CDriverLegalPrepareLoadingScreenOperation::Update: the time the legal screen was shown at
    pattern = Game::Pattern("48 8B 05 ? ? ? ? F2 0F 5A 40 28 F3 0F 11 43 68");
    Timer::ms_instance.SetAddress(Game::Relative<uint8_t*>(pattern.get_first<uint8_t>(3)));

    // The camera of the first terminal, the way the sensing of the camera asks for it
    pattern = Game::Pattern("48 8B 05 ? ? ? ? 83 78 08 00 0F 84 ? ? ? ? 48 8B 00 48 8B 08 48 85 C9 74 ? 48 89 74 24 30 E8 ? ? ? ? 48 8D 54 24 38 48 8B C8 E8");
    Terminal::ms_terminals.SetAddress(Game::Relative<Terminal::Array*>(pattern.get_first<uint8_t>(3)));

    // SceneRendererFacade::SampleRainOccluder, the one of the three samplers of the facade that asks the helper of
    // the occluders of the wetness (CFrameRendererBase::GetWetnessOccluderRendererHelper) for its map
    auto helper = Game::Pattern("48 8B 81 D8 01 00 00 48 85 C0 74 ? 48 8B 80 80 01 00 00").get_first<uint8_t>();
    pattern = Game::Pattern("48 89 5C 24 08 57 48 83 EC 20 48 8B F9 48 8B 0D ? ? ? ? 48 8B DA 48 85 C9 74 ? 48 8B 49 30 E8 ? ? ? ? 48 85 C0 74 ? 4C 8B C3");
    pattern.for_each_result([helper](hook::pattern_match match)
    {
        if (injector::GetBranchDestination(match.get<uint8_t>(32)).get<uint8_t>() == helper)
            SceneRendererFacade::SampleRainOccluder = match.get<bool(const float*, bool*)>();
    });

    FusionDxHook::Init();

    // The frame the game presents: the rain and the camera of the frame are taken here, the drops are drawn when
    // the next frame is about to draw its HUD
    FusionDxHook::D3D11::onPresentEvent += [](IDXGISwapChain* swapChain)
    {
        UpdateDroplets();
        Frame::drawn = false;
        const bool active = WaterDrops::ms_rainIntensity > 0.0f || (WaterDrops::bEnabled && WaterDrops::bForceRain) || WaterDrops::ms_settingsChanged ||
            WaterDrops::ms_numDrops > 0 || WaterDrops::ms_numDropsMoving > 0;
        if (Frame::immediate)
            Frame::Attach(active);
        if (!active)
            return;

        // the targets of the game are only looked at once it has rained
        if (!Frame::immediate)
        {
            Frame::Create(swapChain);
            Frame::Attach(true);
        }
        Xrd::Init(Xrd::RENDERER_D3D11, swapChain);

        ID3D11Resource* backBuffer = nullptr;
        swapChain->GetBuffer(0, __uuidof(ID3D11Resource), (void**)&backBuffer);
        backBuffer->Release();
        Frame::backBuffer = backBuffer;
    };

    FusionDxHook::D3D11::onBeforeResizeEvent += [](IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT)
    {
        // the back buffer and the targets are made anew, the drops start over on them
        Frame::hudTarget = nullptr;
        Frame::boundTarget = nullptr;
        Frame::hudView = nullptr;
        WaterDrops::Reset();
        Xrd::Reset();
    };

    FusionDxHook::D3D11::onReleaseEvent += []()
    {
        // the swap chain goes and its device may go with it: the context gets its own table back while it is there
        if (Frame::immediate)
        {
            Frame::Attach(false);
            Frame::immediate = nullptr;
        }
    };

    FusionDxHook::D3D11::onShutdownEvent += []()
    {
        // the device is gone, nothing of the backend may be handed back to it
        Frame::immediate = nullptr;
        Frame::hudView = nullptr;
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
        // The code of the engine is unpacked when it loads: CEnvironmentManager::IsEnabled. The searches and the
        // hooks are done on a thread of their own, the start of the game checks the signatures of its modules within
        // a few seconds and nothing of this is needed before there is a world that can rain.
        CallbackHandler::RegisterCallbackAtGetSystemTimeAsFileTime([]()
        {
            std::thread(Init).detach();
        }, Game::Pattern("48 8B 05 ? ? ? ? 48 85 C0 74 08 0F B6 80 70 04 00 00 C3"));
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
