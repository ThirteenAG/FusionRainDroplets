// Direct3D 11, the API this game uses, with the feature levels 10.0, 10.1 and 11.0
#define XRD_ENABLE_D3D11
#include "xrd/xrd.h"
#include "GTAV.LensWeather.h"

// Grand Theft Auto V Legacy. The weather effects of the game say how hard it rains and snows on the camera, see
// GTAV.LensWeather.h, and the drops are drawn after the world and its post effects, before the HUD.

namespace Game
{
    // A ray through the world, tested by the game while it goes on with its frame
    struct Probe
    {
        alignas(8) bool active = false;
        alignas(8) uint8_t maxHits = 1;
        uint8_t hits = 0;
        bool ownsHits = true;
        int32_t state = 0;
        void* hitData = nullptr;
    };
    static_assert(offsetof(Probe, state) == 12);
    static void(*StartProbe)(Probe* probe, const __m128* from, const __m128* to, uint32_t include, uint32_t states) = nullptr;
    // true once the probe is done, it can be started again then
    static bool(*GetProbeResult)(Probe* probe, int* result) = nullptr;

    static Probe roofProbe;

    // a function of the plugin as a command of the draw list that is being built
    static void(*QueueCall)(void(*function)(), int) = nullptr;

    // the context this thread records its commands with, in the thread local data of the game
    static uint32_t* tlsIndex = nullptr;
    static uint32_t contextOffset = 0;

    static ID3D11DeviceContext* GetContext()
    {
        auto threadData = reinterpret_cast<uint8_t**>(__readgsqword(0x58))[*tlsIndex];
        auto wrapper = *reinterpret_cast<ID3D11DeviceContext***>(threadData + contextOffset);
        return wrapper[1];
    }
}

static void DrawDrops()
{
    auto context = Game::GetContext();

    // the device stays until the game makes a new one
    static ID3D11Device* device = nullptr;
    ID3D11Device* currentDevice = nullptr;
    context->GetDevice(&currentDevice);
    currentDevice->Release();
    if (device != currentDevice)
    {
        WaterDrops::Reset();
        Xrd::Shutdown();
        Xrd::Init(Xrd::RENDERER_D3D11, currentDevice);
        device = currentDevice;
    }

    Xrd::SetCommandContext(context);
    Xrd::SetTargetState(Xrd::TARGET_STATE_RENDER_TARGET);
    LensWeather::Draw();
    Xrd::SetCommandContext(nullptr);
}

void Init()
{
    WaterDrops::ReadSettings();
    WaterDrops::ms_rainIntensity = 0.0f;

    // the update of all effects, skipped while the game is paused
    auto pattern = hook::pattern("8A 05 ? ? ? ? 0A 05 ? ? ? ? 0A 05 ? ? ? ? 0A 05 ? ? ? ? 0F 85 ? ? ? ? 84 C9 0F 84 ? ? ? ? F3 0F 10 35");
    for (size_t i = 0; i < std::size(Game::pause); i++)
        Game::pause[i] = Relative<bool>(pattern.get_first<uint8_t>(2 + 6 * i));
    Game::timeStep = Relative<float>(pattern.get_first<uint8_t>(42));

    // the time since the character left the water, which starts over while the camera is under water
    pattern = hook::pattern("E8 ? ? ? ? 84 C0 74 06 44 89 63 28 EB 12 F3 0F 10 05");
    Game::IsCameraUnderwater = Relative<bool()>(pattern.get_first<uint8_t>(1));

    pattern = hook::pattern("66 83 F8 01 75 12 48 8B 01 49 8B D1 48 83 C4 60 5D 48 FF A0 A8 00 00 00");
    Game::camera = Relative<Game::Camera>(pattern.get_first<uint8_t>(34));

    // the rain and the snow on the lens, as the game decides about them
    pattern = hook::pattern("48 8D 0C 40 4C 8B C2 49 8B D3 48 8D 1C CB 48 8B CB E8 ? ? ? ? 83 C8 FF");
    Game::StartProbe = Relative<void(Game::Probe*, const __m128*, const __m128*, uint32_t, uint32_t)>(pattern.get_first<uint8_t>(18));
    pattern = hook::pattern("E8 ? ? ? ? 84 C0 0F 84 ? ? ? ? 83 BD 40 08 00 00 02");
    Game::GetProbeResult = Relative<bool(Game::Probe*, int*)>(pattern.get_first<uint8_t>(1));
    Game::StartRoofProbe = [](const __m128& from, const __m128& to, uint32_t include, uint32_t states)
    {
        Game::StartProbe(&Game::roofProbe, &from, &to, include, states);
        return Game::roofProbe.active;
    };
    Game::GetRoofProbeResult = [](int* result)
    {
        return Game::GetProbeResult(&Game::roofProbe, result);
    };
    pattern = hook::pattern("40 38 B4 01 ? ? ? ? 75 ? 48 FF C0 48 83 F8 05");
    Game::skyProbesOffset = *pattern.get_first<uint32_t>(4);
    pattern = hook::pattern("0F 2F B1 ? ? ? ? 72 ? 0F 2F B1 ? ? ? ? 0F 83");
    Game::snowOffset = *pattern.get_first<uint32_t>(3);
    pattern = hook::pattern("48 8B C4 48 89 58 08 48 89 70 10 57 48 83 EC 60 F3 0F 10 99 ? ? ? ?");
    Game::rainOffset = *pattern.get_first<uint32_t>(20);
    static auto LensRainHook = safetyhook::create_mid(pattern.get_first(), [](SafetyHookContext& ctx)
    {
        Game::OnWeatherUpdate(ctx.rcx, ctx.xmm2.f32[0]);
    });

    // The update of the camera effects, which starts the ones that were asked for and forgets the requests
    pattern = hook::pattern("48 8B C4 48 89 58 08 48 89 68 10 48 89 70 18 48 89 78 20 41 54 41 56 41 57 48 83 EC 30 48 8B 05 ? ? ? ? 48 8B F9 48 8B 50 08");
    static auto LensEffectsHook = safetyhook::create_mid(pattern.get_first(), [](SafetyHookContext& ctx)
    {
        Game::OnLensEffectsUpdate(reinterpret_cast<Game::LensEffect*>(ctx.rcx));
    });

    // the start of a particle effect
    pattern = hook::pattern("48 8B C4 48 89 58 10 48 89 70 18 55 57 41 54 41 56 41 57 48 8B EC 48 81 EC 80 00 00 00 8B 15");
    static auto StartEffectHook = safetyhook::create_mid(pattern.get_first(), [](SafetyHookContext& ctx)
    {
        Game::OnEffectStart(reinterpret_cast<Game::ParticleEffect*>(ctx.rcx));
    });

    pattern = hook::pattern("40 53 48 83 EC 20 48 8B D9 48 8B 0D ? ? ? ? BA 08 00 00 00 E8 ? ? ? ? 33 D2 8D 4A 10 E8 ? ? ? ? 48 85 C0 74 04 48 89 58 08");
    Game::QueueCall = pattern.get_first<void(void(*)(), int)>(0);

    // the function that sets the render targets of the context of the thread
    pattern = hook::pattern("48 83 EC 68 8B 05 ? ? ? ? 65 48 8B 14 25 58 00 00 00");
    Game::tlsIndex = Relative<uint32_t>(pattern.get_first<uint8_t>(6));
    pattern = hook::pattern("B8 ? ? ? ? 48 8B 0C 08 48 8B 01 FF 90 08 01 00 00 48 83 C4 68 C3");
    Game::contextOffset = *pattern.get_first<uint32_t>(1);

    // The end of the scene in its draw list: the post effects are done and the back buffer is set for the last effects
    // of the world, the HUD follows with a list of its own. Nothing is drawn behind the pause menu.
    pattern = hook::pattern("B9 FF 00 00 00 E8 ? ? ? ? E8 ? ? ? ? 33 D2 8D 4A 28 E8");
    static auto SceneEndHook = safetyhook::create_mid(pattern.get_first(10), [](SafetyHookContext&)
    {
        if (LensWeather::Needed() && !Game::IsPaused())
            Game::QueueCall(DrawDrops, 0);
    });
}

extern "C" __declspec(dllexport) void InitializeASI()
{
    std::call_once(CallbackHandler::flag, []()
    {
        RegisterOldPluginCheck();
        // the code of the game is unpacked after the start
        CallbackHandler::RegisterCallbackAtGetSystemTimeAsFileTime(Init, hook::pattern("48 8B C4 48 89 58 08 48 89 70 10 57 48 83 EC 60 F3 0F 10 99 ? ? ? ?"));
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
