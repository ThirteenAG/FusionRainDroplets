// Direct3D 9 and Direct3D 11, the two renderers of the game (Renderer in its settings.ini)
#define XRD_ENABLE_D3D9
#define XRD_ENABLE_D3D11
#include "xrd/xrd.h"
#include <d3d9.h>
#include <dxgi.h>

// L.A. Noire. The weather of the game says how hard it rains, the scene cells say whether the camera can see the
// sky at all, and a ray from the camera up into the world says whether a roof, an awning, a bridge or a car is over
// it.
// The drops are drawn after the post effects of the world, before the frame is copied for the menus and before
// the HUD. Under Direct3D 9 the game records what it draws and a thread of its own plays it to the device, so the
// drops are drawn on that thread, in their place among the commands of the frame.

struct Vec4
{
    float x, y, z, w;
};

namespace GameApplication
{
    // The pauses of the game (menus, the notebook, loading) are a list of the ones that hold it
    struct Instance
    {
        uint8_t pad[0x14];
        bool m_DebugPause;
        uint8_t pad15[3];
        void** m_PauseIDsBegin;
        void** m_PauseIDsEnd;
    };

    GameRef<Instance*> m_Instance;

    bool IsPaused()
    {
        auto app = m_Instance.get();
        return app && (app->m_PauseIDsBegin != app->m_PauseIDsEnd || app->m_DebugPause);
    }
}

namespace EngineCameraManager
{
    // The camera the frame is drawn with, in the cinematics too: its transform holds the right, up and forward axes
    // and the position, and m_Cut is set for the frame the camera jumps to another shot
    struct Camera
    {
        uint8_t pad[0x90];
        Vec4 m_CameraTransform[4];
        uint8_t padD0[0xF9 - 0xD0];
        bool m_Cut;
    };
    static_assert(offsetof(Camera, m_Cut) == 0xF9);

    GameRef<Camera*> m_Instance;
}

namespace WeatherManager
{
    struct Instance
    {
        uint8_t pad[0xB2];
        bool m_ParticlesRainEnabled;
        uint8_t padB3[0x4E0 - 0xB3];
        float m_ParticlesStrength;
        uint8_t pad4E4[0x885 - 0x4E4];
        bool m_DisableRainSplashes;
    };
    static_assert(offsetof(Instance, m_ParticlesStrength) == 0x4E0);
    static_assert(offsetof(Instance, m_DisableRainSplashes) == 0x885);

    // the weather of the sky that is shown has rain in it
    bool(__fastcall* IsRaining)(Instance* weather) = nullptr;
}

namespace SceneCellManager
{
    // The cell the camera is in, and whether the sky can be seen from it: false in every interior
    GameRef<uint8_t*> m_Instance;

    bool CanSeeOutside()
    {
        auto manager = m_Instance.get();
        if (!manager)
            return false;
        auto cells = *reinterpret_cast<uint8_t**>(manager + 0x3C);
        auto cell = *reinterpret_cast<uint8_t**>(cells + 0x04);
        return (*(cell + 0x34) & 1) != 0;
    }
}

namespace CinematicLANoireManager
{
    // The cinematic in the foreground, a weak reference: an index into the table of the objects that are alive
    GameRef<uint8_t*> m_Instance;
    GameRef<uint8_t*> WeakRefTable;

    bool IsPlaying()
    {
        auto manager = m_Instance.get();
        if (!manager)
            return false;
        const uint16_t handle = *reinterpret_cast<uint16_t*>(manager + 0x08);
        if (handle == 0xFFFF)
            return false;
        auto entries = *reinterpret_cast<uint8_t**>(WeakRefTable.get() + 0x08);
        auto cinematic = *reinterpret_cast<void****>(entries + handle * 8 + 4);
        if (!cinematic)
            return false;
        // Cinematic::IsPlaying
        return reinterpret_cast<bool(__thiscall*)(void*)>((*cinematic)[0x44 / sizeof(void*)])(cinematic);
    }
}

namespace RaycastManager
{
    struct Intersection
    {
        Vec4 hitPosition;
        Vec4 normal;
        float fraction;
        bool hit;
        void* m_RootCollidable;
        uint32_t m_CollisionFilterInfo;
    };
    static_assert(sizeof(Intersection) == 0x30);

    // the static world only: buildings, roofs, awnings and bridges
    constexpr int32_t Raycast_StaticOnly = 0x19;
    // the cars: a camera of a cutscene can be inside one
    constexpr int32_t Raycast_FindVehicle = 0x15;

    bool(__stdcall* CastRay)(const Vec4* from, const Vec4* to, Intersection* out, int32_t layer, uint32_t group, void* workspace) = nullptr;
}

// What the weather update decides about rain on the camera, handed from the game thread to the render thread
static std::mutex lensRainMutex;
static float lensRainIntensity = 0.0f;
static uint32_t lensClears = 0;
static std::atomic<uint32_t> lensRainUpdates = 0;

// How far above the camera a roof keeps the rain off it
constexpr float RoofProbeHeight = 40.0f;

static IDXGISwapChain** ppSwapChain = nullptr;

namespace Engine
{
    // The device of Direct3D 9, as the renderer of the game made it
    IDirect3DDevice9* pDevice9 = nullptr;

    // The engine of the renderer and, in it, the device the game draws through: under Direct3D 9 the one that
    // records the commands for the thread that draws
    GameRef<uint8_t*> g_p3DEngine;
    ptrdiff_t AbstractDeviceOffset = 0;

    // AbstractDevice::CallOnRenderThread: the callback runs on the thread that draws, in its place among the
    // commands recorded so far, or right away when the game draws on one thread
    void CallOnRenderThread(void (__cdecl* callback)(uint32_t), uint32_t data)
    {
        auto device = *reinterpret_cast<void**>(g_p3DEngine.get() + AbstractDeviceOffset);
        reinterpret_cast<void(__thiscall*)(void*, void(__cdecl*)(uint32_t), uint32_t)>((*reinterpret_cast<void***>(device))[65])(device, callback, data);
    }
}

// What the drops of a frame are drawn with, worked out on the thread of the game
struct FrameState
{
    uint32_t clears;
    bool paused;
    float intensity;
    bool hasCamera;
    Vec4 right, up, at, pos;
};

static FrameState GatherFrame()
{
    FrameState frame{};

    // A weather update that stopped without the game being paused leaves no rain behind
    static uint32_t lastUpdates = 0;
    static int32_t framesWithoutUpdate = 0;
    const uint32_t updates = lensRainUpdates;
    frame.paused = GameApplication::IsPaused();
    if (updates != lastUpdates || frame.paused)
        framesWithoutUpdate = 0;
    else if (framesWithoutUpdate < 10)
        framesWithoutUpdate++;
    lastUpdates = updates;

    {
        std::lock_guard<std::mutex> lock(lensRainMutex);
        frame.intensity = framesWithoutUpdate < 10 ? lensRainIntensity : 0.0f;
        frame.clears = lensClears;
    }

    // The columns of the transform of the camera are its right, up and forward axes and its position, in a world
    // whose up is y. The effect takes right as pointing to the left of the screen, the way RenderWare has it, or the
    // drops drift the wrong way when the camera turns.
    if (auto camera = EngineCameraManager::m_Instance.get())
    {
        const auto& m = camera->m_CameraTransform;
        frame.hasCamera = true;
        frame.right = { -m[0].x, -m[0].y, -m[0].z, 0.0f };
        frame.up = m[1];
        frame.at = m[2];
        frame.pos = m[3];
    }
    return frame;
}

static void DrawDrops(const FrameState& frame)
{
    // Off leaves the device alone; a change of the settings is still picked up, so the drops come back when they
    // are turned on again
    WaterDrops::ApplyChangedSettings();
    if (!WaterDrops::bEnabled)
    {
        if (WaterDrops::ms_numDrops > 0)
            WaterDrops::Clear();
        return;
    }

    if (Engine::pDevice9)
        Xrd::Init(Xrd::RENDERER_D3D9, Engine::pDevice9);
    else
        Xrd::Init(Xrd::RENDERER_D3D11, *ppSwapChain);

    WaterDrops::isPaused = frame.paused;
    WaterDrops::ms_rainIntensity = frame.intensity;

    // A cutscene starts with a clean lens, and so does every shot it cuts to
    static uint32_t lastClears = 0;
    if (frame.clears != lastClears)
    {
        lastClears = frame.clears;
        WaterDrops::Clear();
    }

    if (frame.hasCamera)
    {
        WaterDrops::right = { frame.right.x, frame.right.y, frame.right.z };
        WaterDrops::up = { frame.up.x, frame.up.y, frame.up.z };
        WaterDrops::at = { frame.at.x, frame.at.y, frame.at.z };
        WaterDrops::pos = { frame.pos.x, frame.pos.y, frame.pos.z };
    }

    WaterDrops::Process();
    WaterDrops::Render();
}

// The frames on their way to the thread that draws under Direct3D 9; the game is never this many frames ahead of it
static FrameState pendingFrames[64];
static uint32_t pendingFrameCount = 0;

static void __cdecl DrawDropsOnRenderThread(uint32_t index)
{
    DrawDrops(pendingFrames[index % std::size(pendingFrames)]);
}

static void SceneDone()
{
    if (Engine::pDevice9)
    {
        const uint32_t index = pendingFrameCount++;
        pendingFrames[index % std::size(pendingFrames)] = GatherFrame();
        Engine::CallOnRenderThread(DrawDropsOnRenderThread, index);
    }
    else if (*ppSwapChain)
    {
        DrawDrops(GatherFrame());
    }
}

SafetyHookInline shDeviceReset = {};
HRESULT STDMETHODCALLTYPE DeviceReset(IDirect3DDevice9* pDevice, D3DPRESENT_PARAMETERS* pPresentationParameters)
{
    // what the drops hold of the device has to go before a reset (a change of the resolution or the window mode)
    WaterDrops::Reset();
    return shDeviceReset.unsafe_stdcall<HRESULT>(pDevice, pPresentationParameters);
}

SafetyHookInline shWeatherUpdate = {};
void __fastcall WeatherUpdate(WeatherManager::Instance* weather, void* edx, float delta)
{
    shWeatherUpdate.unsafe_thiscall(weather, delta);

    // no device yet, or the drops are off
    if ((!Engine::pDevice9 && !*ppSwapChain) || !WaterDrops::bEnabled)
        return;

    // a cutscene that starts, or a cut to another shot of it
    static bool wasCutscene = false;
    const bool cutscene = CinematicLANoireManager::IsPlaying();
    auto camera = EngineCameraManager::m_Instance.get();
    const bool clear = cutscene && (!wasCutscene || (camera && camera->m_Cut));
    wasCutscene = cutscene;

    float intensity = 0.0f;
    if (weather->m_ParticlesRainEnabled && !weather->m_DisableRainSplashes && weather->m_ParticlesStrength > 0.0f &&
        WeatherManager::IsRaining(weather) && SceneCellManager::CanSeeOutside())
    {
        if (camera)
        {
            const auto& pos = camera->m_CameraTransform[3];
            alignas(16) Vec4 from = { pos.x, pos.y, pos.z, 1.0f };
            alignas(16) Vec4 to = { pos.x, pos.y + RoofProbeHeight, pos.z, 1.0f };
            alignas(16) RaycastManager::Intersection hit{};
            bool roof = RaycastManager::CastRay(&from, &to, &hit, RaycastManager::Raycast_StaticOnly, 0, nullptr);
            if (!roof)
            {
                hit = {};
                roof = RaycastManager::CastRay(&from, &to, &hit, RaycastManager::Raycast_FindVehicle, 0, nullptr);
            }
            if (!roof)
                intensity = std::clamp(weather->m_ParticlesStrength, 0.0f, 1.0f);
        }
    }

    {
        std::lock_guard<std::mutex> lock(lensRainMutex);
        lensRainIntensity = intensity;
        if (clear)
            lensClears++;
    }
    lensRainUpdates++;
}

void Init()
{
    WaterDrops::ReadSettings();
    WaterDrops::ms_rainIntensity = 0.0f;

    auto pattern = hook::pattern("A1 ? ? ? ? 8B 48 18 3B 48 1C 75 ? 80 78 14 00 75 ? 8B 15");
    GameApplication::m_Instance.SetAddress(*pattern.get_first<GameApplication::Instance**>(1));

    // RenderLoop::DoRender: the camera of the frame, then the weather that is drawn with it
    pattern = hook::pattern("8B 1D ? ? ? ? 8B 13 8B 35 ? ? ? ? 8B 42 08 8B CB 89 74 24 18");
    EngineCameraManager::m_Instance.SetAddress(*pattern.get_first<EngineCameraManager::Camera**>(10));

    // WeatherManager::RenderEffects: rain particles on, splashes not switched off, rain falling, and a sky to fall from
    pattern = hook::pattern("80 BE B2 00 00 00 00 0F 84 ? ? ? ? 80 BE 85 08 00 00 00 0F 85 ? ? ? ? F3 0F 10 86 E0 04 00 00 0F 2F 05 ? ? ? ? 76 ? A1");
    SceneCellManager::m_Instance.SetAddress(*pattern.get_first<uint8_t**>(44));

    pattern = hook::pattern("A1 ? ? ? ? 0F B7 40 08 B9 FF FF 00 00 56 66 3B C1 74 ? 8B 35 ? ? ? ? 0F B7 D0 8B 46 08 8B 4C D0 04 85 C9 74 ? 8B 11 8B 42 44 FF D0 84 C0");
    CinematicLANoireManager::m_Instance.SetAddress(*pattern.get_first<uint8_t**>(1));
    CinematicLANoireManager::WeakRefTable.SetAddress(*pattern.get_first<uint8_t**>(22));

    pattern = hook::pattern("8B 81 94 00 00 00 0F B7 40 28 BA FF FF 00 00 66 3B C2 8B 15 ? ? ? ? 56 75 ? 33 C0 EB");
    WeatherManager::IsRaining = pattern.get_first<bool(__fastcall)(WeatherManager::Instance*)>();

    pattern = hook::pattern("E8 ? ? ? ? 6A 00 6A 00 6A 12 8D 54 24 5C 52 8D 44 24 40 50 8D 4C 24 54 51 E8");
    RaycastManager::CastRay = (decltype(RaycastManager::CastRay))injector::GetBranchDestination(pattern.get_first(26)).as_int();

    // The swap chain of Direct3D 11, kept by the game where it made it
    pattern = hook::pattern("8D 84 24 C8 00 00 00 50 89 15 ? ? ? ? E8 ? ? ? ? 57 89 BC 24 DC 01 00 00");
    ppSwapChain = *pattern.get_first<IDXGISwapChain**>(10);

    // WeatherManager::Update, on the thread of the game, where the world can be probed
    pattern = hook::pattern("55 8B EC 83 E4 F0 F3 0F 10 45 08 81 EC 94 03 00 00 53 8B D9 F3 0F 10 53 14");
    shWeatherUpdate = safetyhook::create_inline(pattern.get_first(0), WeatherUpdate);

    // The renderer of Direct3D 9 makes a pure device where the driver offers one, which cannot tell what state it
    // is in: the drops could not put back what they change. The device is made an ordinary one, as the --npd option
    // of the game does.
    pattern = hook::pattern("F6 05 ? ? ? ? 02 75 05 83 4C 24 18 10");
    injector::MakeNOP(pattern.get_first(9), 5, true);

    // The device of Direct3D 9, handed to the object of the game that wraps it
    pattern = hook::pattern("68 40 59 00 00 E8 ? ? ? ? 89 44 24 24 89 9C 24 20 0C 00 00");
    static auto WrapDevice = safetyhook::create_mid(injector::GetBranchDestination(pattern.get_first(36)).as_int(), [](SafetyHookContext& ctx)
    {
        auto pDevice = *reinterpret_cast<IDirect3DDevice9**>(ctx.esp + 8);
        if (Engine::pDevice9 != pDevice)
        {
            WaterDrops::Reset();
            Xrd::Shutdown();
            Engine::pDevice9 = pDevice;
        }
        if (!shDeviceReset)
            shDeviceReset = safetyhook::create_inline((*reinterpret_cast<void***>(pDevice))[16], DeviceReset);
    });

    // DX9_Engine::CopyBackBufferBeforeUI: where the engine keeps the device the game draws through
    pattern = hook::pattern("8B 81 ? ? ? ? 8B 89 ? ? ? ? 8B 10 8B 92 C4 00 00 00 51");
    Engine::AbstractDeviceOffset = *pattern.get_first<int32_t>(2);

    // PostProcessEffects::Display, after the last post effect and before the frame is copied for the menus: the
    // world is done there and the HUD is not drawn yet
    pattern = hook::pattern("80 7B 3C 00 74 ? 8B 0D ? ? ? ? E8 ? ? ? ? 80 7B 47 00 0F 84");
    Engine::g_p3DEngine.SetAddress(*pattern.get_first<uint8_t**>(8));
    static auto SceneDoneHook = safetyhook::create_mid(pattern.get_first(0), [](SafetyHookContext& ctx)
    {
        SceneDone();
    });
}

extern "C" __declspec(dllexport) void InitializeASI()
{
    std::call_once(CallbackHandler::flag, []()
    {
        RegisterOldPluginCheck();
        // The code of the game is unpacked after it starts: WeatherManager::Update
        CallbackHandler::RegisterCallbackAtGetSystemTimeAsFileTime(Init, hook::pattern("55 8B EC 83 E4 F0 F3 0F 10 45 08 81 EC 94 03 00 00 53 8B D9 F3 0F 10 53 14"));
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
