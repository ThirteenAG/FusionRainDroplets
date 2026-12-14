// Direct3D 12, the API this game uses
#define XRD_ENABLE_D3D12
#include "xrd/xrd.h"
#include "GTAV.LensWeather.h"

// Grand Theft Auto V Enhanced. The weather effects of the game say how hard it rains and snows on the camera, see
// GTAV.LensWeather.h, and the drops are drawn after the world and its post effects, before the HUD.

namespace Game
{
    // the probes the game keeps for its effects, one of them is taken by its number
    struct PooledProbe
    {
        alignas(8) bool active;
        uint8_t unused[0x10];
    };
    static_assert(sizeof(PooledProbe) == 0x18);
    static PooledProbe* probes = nullptr;
    static int8_t(*StartProbe)(const __m128* from, const __m128* to, uint32_t include, uint8_t states) = nullptr;
    static bool(*GetProbeResult)(PooledProbe* probe, int* result) = nullptr;
    static int8_t roofProbe = -1;

    // a command of the draw list that is being built, the commands are aligned to 8 bytes
    struct CallCommand
    {
        uint32_t header;
        void(*function)();
    };
    constexpr uint32_t callCommand = 0x32004;
    constexpr uint32_t commandMask = 0xFFF00000;
    static void*(*AllocateCommand)(int size, int) = nullptr;

    struct Texture
    {
        uint8_t unused[0x48];
        ID3D12Resource* resource;
    };
    struct TargetView
    {
        void* functions;
        Texture* texture;
    };

    // With frame generation the game draws the HUD into a texture of its own, and the image without it into another one
    struct FrameGenerator
    {
        virtual void Function0() = 0;
        virtual void Function1() = 0;
        virtual void Function2() = 0;
        virtual void Function3() = 0;
        virtual bool IsHudSeparate() = 0;
    };
    static FrameGenerator** frameGenerator = nullptr;
    static TargetView** imageWithoutHud = nullptr;

    // of the object of the device
    static void** device = nullptr;
    static uint32_t getBackBufferOffset = 0;
    // sets everything of the context again that somebody else changed in its command list
    static void(*RestoreContext)(void* device, uint8_t* context) = nullptr;

    // the context this thread records its commands with, in the thread local data of the game, and its command list
    static uint32_t* tlsIndex = nullptr;
    static uint32_t contextOffset = 0;
    static uint32_t commandListOffset = 0;
    static uint32_t graphicsOffset = 0;

    // The range says which parts of the texture, all of them here. The barriers are collected until they are flushed.
    static void(*Transition)(uint8_t* context, bool force, Texture* texture, const uint16_t* range, uint8_t state) = nullptr;
    static void(*FlushBarriers)(uint8_t* commandList) = nullptr;
    static ID3D12GraphicsCommandList*(*GetCommandList)(uint8_t* commandList) = nullptr;
    constexpr uint8_t stateRenderTarget = 0x4B;

    static uint8_t* GetContext()
    {
        auto threadData = reinterpret_cast<uint8_t**>(__readgsqword(0x58))[*tlsIndex];
        return *reinterpret_cast<uint8_t**>(threadData + contextOffset);
    }

    static TargetView* GetSceneTarget()
    {
        if (*frameGenerator != nullptr && (*frameGenerator)->IsHudSeparate())
            return *imageWithoutHud;

        auto functions = *static_cast<uint8_t**>(*device);
        auto getBackBuffer = *reinterpret_cast<TargetView*(**)(void*)>(functions + getBackBufferOffset);
        return getBackBuffer(*device);
    }

    static void QueueCall(void(*function)())
    {
        auto command = static_cast<CallCommand*>(AllocateCommand(sizeof(CallCommand), 0));
        command->function = function;
        command->header = (command->header & commandMask) | callCommand;
    }
}

static void DrawDrops()
{
    auto context = Game::GetContext();
    auto texture = Game::GetSceneTarget()->texture;

    // the device stays until the game makes a new one
    static ID3D12Device* device = nullptr;
    ID3D12Device* currentDevice = nullptr;
    texture->resource->GetDevice(IID_PPV_ARGS(&currentDevice));
    currentDevice->Release();
    if (device != currentDevice)
    {
        WaterDrops::Reset();
        Xrd::Shutdown();
        Xrd::Init(Xrd::RENDERER_D3D12, currentDevice);
        device = currentDevice;
    }

    constexpr uint16_t wholeTexture[3] = { 0xFFFF, 0xFFFF, 0xFFFF };
    context[Game::graphicsOffset] = 1;
    Game::Transition(context, false, texture, wholeTexture, Game::stateRenderTarget);
    Game::FlushBarriers(context + Game::commandListOffset);

    Xrd::RenderTarget target;
    target.resource = texture->resource;
    Xrd::SetTarget(&target);
    Xrd::SetCommandContext(Game::GetCommandList(context + Game::commandListOffset));
    LensWeather::Draw();
    Xrd::SetCommandContext(nullptr);

    Game::RestoreContext(*Game::device, context);
}

void Init()
{
    WaterDrops::ReadSettings();
    WaterDrops::ms_rainIntensity = 0.0f;

    // the update of all effects, skipped while the game is paused
    auto pattern = hook::pattern("84 C8 0F 85 ? ? ? ? 0F B6 05 ? ? ? ? 0A 05 ? ? ? ? 0A 05 ? ? ? ? 0A 05 ? ? ? ? 0F 85 ? ? ? ? F3 0F 10 35");
    for (size_t i = 0; i < std::size(Game::pause); i++)
        Game::pause[i] = Relative<bool>(pattern.get_first<uint8_t>(11 + 6 * i));
    Game::timeStep = Relative<float>(pattern.get_first<uint8_t>(43));

    // the time since the character left the water, which starts over while the camera is under water
    pattern = hook::pattern("24 03 3C 02 75 ? E8 ? ? ? ? 84 C0 74 ? C7 46 28 00 00 00 00");
    Game::IsCameraUnderwater = Relative<bool()>(pattern.get_first<uint8_t>(7));

    pattern = hook::pattern("41 F6 41 04 80 48 8D 0D ? ? ? ? 48 0F 44 C8 0F 28 41 30");
    Game::camera = Relative<Game::Camera>(pattern.get_first<uint8_t>(8));

    pattern = hook::pattern("56 57 53 48 81 EC A0 08 00 00 31 FF 80 3D");
    Game::StartProbe = pattern.get_first<int8_t(const __m128*, const __m128*, uint32_t, uint8_t)>();
    Game::probes = Relative<Game::PooledProbe>(pattern.get_first<uint8_t>(14), 1);
    pattern = hook::pattern("56 57 53 48 83 EC 20 8B 59 0C 83 FB 03 75 ? C7 02 00 00 00 00 E9 ? ? ? ? 48 89 CE 80 79 09 01");
    Game::GetProbeResult = pattern.get_first<bool(Game::PooledProbe*, int*)>();
    Game::StartRoofProbe = [](const __m128& from, const __m128& to, uint32_t include, uint32_t states)
    {
        Game::roofProbe = Game::StartProbe(&from, &to, include, static_cast<uint8_t>(states));
        return Game::roofProbe >= 0;
    };
    Game::GetRoofProbeResult = [](int* result)
    {
        // the game ends all its probes when it loads another session
        auto& probe = Game::probes[Game::roofProbe];
        return !probe.active || Game::GetProbeResult(&probe, result);
    };

    // the rain and the snow on the lens, as the game decides about them
    pattern = hook::pattern("66 0F 6F 86 ? ? ? ? 80 BE ? ? ? ? 00 0F 94 C0 66 0F 7E C1");
    Game::skyProbesOffset = *pattern.get_first<uint32_t>(4);
    pattern = hook::pattern("56 57 48 83 EC 58 44 0F 29 44 24 ? 0F 29 7C 24 ? 0F 29 74 24 ? 44 0F 28 C2 48 89 CE F3 0F 10 81 ? ? ? ? F3 0F 10 89");
    Game::rainOffset = *pattern.get_first<uint32_t>(33);
    Game::snowOffset = *pattern.get_first<uint32_t>(41);
    static auto LensRainHook = safetyhook::create_mid(pattern.get_first(), [](SafetyHookContext& ctx)
    {
        Game::OnWeatherUpdate(ctx.rcx, ctx.xmm2.f32[0]);
    });

    // The update of the camera effects, which starts the ones that were asked for and forgets the requests
    pattern = hook::pattern("41 57 41 56 41 54 56 57 55 53 48 83 EC 20 49 89 CF 48 8B 05 ? ? ? ? 48 8B 40 08 48 85 C0 0F 84 ? ? ? ? F6 80 4B 14 00 00 40");
    static auto LensEffectsHook = safetyhook::create_mid(pattern.get_first(), [](SafetyHookContext& ctx)
    {
        Game::OnLensEffectsUpdate(reinterpret_cast<Game::LensEffect*>(ctx.rcx));
    });

    // the start of a particle effect
    pattern = hook::pattern("41 57 41 56 56 57 55 53 48 81 EC 88 00 00 00 44 0F 29 4C 24 ? 44 0F 29 44 24 ? 0F 29 7C 24 ? 0F 29 74 24 ? 48 89 CF 4C 8B 3D");
    static auto StartEffectHook = safetyhook::create_mid(pattern.get_first(), [](SafetyHookContext& ctx)
    {
        Game::OnEffectStart(reinterpret_cast<Game::ParticleEffect*>(ctx.rcx));
    });

    // The last post effect, which picks the texture the finished image goes to: the one without the HUD or the back
    // buffer. Before that it gets the context of the thread and the device.
    pattern = hook::pattern("48 8B 04 C1 48 8B 90 ? ? ? ? 48 8B 0D ? ? ? ? 48 8B 01 41 B8 2D 00 00 00 FF 90 00 07 00 00 48 8B 0D ? ? ? ? 48 85 C9 4C 8B AC 24 ? ? ? ? 74 ? 48 8B 01 FF 50 20 84 C0 74 ? 4C 8B 25");
    Game::contextOffset = *pattern.get_first<uint32_t>(7);
    Game::device = Relative<void*>(pattern.get_first<uint8_t>(14));
    Game::frameGenerator = Relative<Game::FrameGenerator*>(pattern.get_first<uint8_t>(36));
    Game::imageWithoutHud = Relative<Game::TargetView*>(pattern.get_first<uint8_t>(66));
    pattern = hook::pattern("4C 8B 25 ? ? ? ? EB ? 8B 05 ? ? ? ? 65 48 8B 0C 25 58 00 00 00 48 8B 04 C1 80 B8 ? ? ? ? 00 75 ? E8 ? ? ? ? 48 8B 0D ? ? ? ? 48 8B 01 FF 90 ? ? ? ? 49 89 C4");
    Game::tlsIndex = Relative<uint32_t>(pattern.get_first<uint8_t>(11));
    Game::getBackBufferOffset = *pattern.get_first<uint32_t>(54);

    pattern = hook::pattern("C6 87 ? ? ? ? 01 0F B7 44 24 ? 66 89 44 24 ? 8B 44 24 ? 89 44 24 ? C6 44 24 ? 4B 48 89 F9 31 D2 49 89 D9 E8");
    Game::graphicsOffset = *pattern.get_first<uint32_t>(2);
    Game::Transition = Relative<void(uint8_t*, bool, Game::Texture*, const uint16_t*, uint8_t)>(pattern.get_first<uint8_t>(39));
    pattern = hook::pattern("41 57 41 56 41 54 56 57 53 B8 28 00 01 00 E8 ? ? ? ? 48 29 C4 49 89 CE 44 8B 89 B0 00 01 00");
    Game::FlushBarriers = pattern.get_first<void(uint8_t*)>();

    // after the upscalers the game sets its context up again, which starts with its command list
    pattern = hook::pattern("56 48 83 EC 30 48 89 D6 48 83 BA ? ? ? ? 00 74 ? 48 8D 8E ? ? ? ? E8");
    Game::RestoreContext = pattern.get_first<void(void*, uint8_t*)>();
    Game::commandListOffset = *pattern.get_first<uint32_t>(21);
    Game::GetCommandList = Relative<ID3D12GraphicsCommandList*(uint8_t*)>(pattern.get_first<uint8_t>(26));

    pattern = hook::pattern("56 57 48 83 EC 28 48 89 CE 48 8B 3D ? ? ? ? 8B 87 30 18 00 00 89 C1 81 E1 FF FF FF 00 01 F1 83 C1 10");
    Game::AllocateCommand = pattern.get_first<void*(int, int)>();

    // The end of the scene in its draw list, right behind another call of a function: the post effects are done, the HUD
    // follows with a list of its own. Nothing is drawn behind the pause menu.
    pattern = hook::pattern("B9 FF 00 00 00 E8 ? ? ? ? 48 8B 05 ? ? ? ? 8B A8 30 18 00 00");
    static auto SceneEndHook = safetyhook::create_mid(pattern.get_first(), [](SafetyHookContext&)
    {
        if (LensWeather::Needed() && !Game::IsPaused())
            Game::QueueCall(DrawDrops);
    });
}

extern "C" __declspec(dllexport) void InitializeASI()
{
    std::call_once(CallbackHandler::flag, []()
    {
        RegisterOldPluginCheck();
        // the code of the game is unpacked after the start
        CallbackHandler::RegisterCallbackAtGetSystemTimeAsFileTime(Init, hook::pattern("56 57 48 83 EC 58 44 0F 29 44 24 ? 0F 29 7C 24 ? 0F 29 74 24 ? 44 0F 28 C2 48 89 CE F3 0F 10 81"));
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
