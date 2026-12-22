// Direct3D 8, the API this game uses
#define XRD_ENABLE_D3D8
#include "xrd/xrd.h"

// ---------------------------------------------------------------------------
// GTA III. What the drops answer to is the original effect, see the Neo
// water drops of skygfx: the same functions of the game are hooked and the
// same particle types are turned into drops. How the drops are drawn is not in
// this file, that is the renderer in source/xrd, which WaterDrops drives.
// ---------------------------------------------------------------------------

// the particle types of this game, see tSplashParticles in the original
enum tSplashParticles
{
    PARTICLE_WHEEL_WATER = 3,
    PARTICLE_BLOOD = 4,
    PARTICLE_BLOOD_SMALL = 5,
    PARTICLE_BLOOD_SPURT = 6,
    PARTICLE_WATER = 9,
    PARTICLE_SPLASH = 20,
    PARTICLE_RAINDROP = 27,
    PARTICLE_RAINDROP_SMALL = 28,
    PARTICLE_RAIN_SPLASH = 29,
    PARTICLE_RAIN_SPLASH_BIGGROW = 30,
    PARTICLE_RAIN_SPLASHUP = 31,
    PARTICLE_WATERSPRAY = 32,
    PARTICLE_CAR_SPLASH = 37,
    PARTICLE_BOAT_SPLASH = 38,
    PARTICLE_BOAT_THRUSTJET = 39,
    PARTICLE_BOAT_WAKE = 40,
    PARTICLE_WATER_HYDRANT = 41,
    PARTICLE_WATER_CANNON = 42,
    PARTICLE_PED_SPLASH = 44,
    PARTICLE_RAINDROP_2D = 67
};

// the camera modes, the drops are not visible in the first few
enum
{
    CAM_TOPDOWN1 = 1,
    CAM_TOPDOWN2 = 2,
    CAM_FIRSTPERSON = 16,
    CAM_TOPDOWNPED = 37
};

// one of the two functions that add a particle takes the colour of the particle
struct RwRGBA
{
    uint8_t r, g, b, a;
};

// the length of a splash, in frames of the game, and the distance from the
// camera the original effect lets it go
constexpr auto SPLASH_DURATION = 14;
constexpr auto SPLASH_DISTANCE = 20.0f;

// ---------------------------------------------------------------------------
// The game, what is found in its code when the plugin starts, see FindGame
// ---------------------------------------------------------------------------

GameRef<float> CTimer__ms_fTimeStep;	// CTimer::ms_fTimeStep
// The game counts a frame in frames of 50 Hz, the effect wants seconds per
// frame, which is what this holds, see where it is set.
static float timeStepSeconds = 0.0f;
GameRef<float> CWeather__Rain;			// CWeather::Rain
GameRef<bool> CCutsceneMgr__ms_running;	// CCutsceneMgr::ms_running
uint8_t* TheCamera = nullptr;			// TheCamera
uint8_t* Scene = nullptr;				// Scene, its camera is the second member
void** ppRwD3DDevice = nullptr;			// RwD3DDevice

static bool(__cdecl* CCullZones__CamNoRain)() = nullptr;
static bool(__cdecl* CCullZones__PlayerNoRain)() = nullptr;
static bool(__cdecl* FindPlayerVehicle)() = nullptr;

struct CPad;

static CPad*(__cdecl* CPad__GetPad)(int) = nullptr;
static bool(__thiscall* CPad__GetLookBehindForCar)(CPad*) = nullptr;
static bool(__thiscall* CPad__GetLookLeft)(CPad*) = nullptr;
static bool(__thiscall* CPad__GetLookRight)(CPad*) = nullptr;

// CParticleObject::ms_aAudioHydrants, the eight hydrants of the map spray as well
struct AudioHydrant
{
    int entity;
    void* particleObject;
};
static AudioHydrant* audioHydrants = nullptr;

// CParticleObject is a CPlaceable_III, its matrix sits behind the vtable of the
// object and the position of that matrix is the position of the object
constexpr auto PLACEABLE_POSITION = 0x34;

static bool NoRain()
{
    return CCullZones__CamNoRain() || CCullZones__PlayerNoRain();
}

// the mode of the camera that is in use
static short GetCamMode()
{
    const uint8_t active = *(TheCamera + 0x76);
    const uint8_t* cam = TheCamera + 0x1A4 + active * 0x1A4;

    return *(short*)(cam + 0xC);
}

// A camera the drops are not visible in: looking straight down, or looking
// around inside a car, is one where they would sit in the middle of the view,
// so the original effect stops them there.
static bool CameraSeesDrops()
{
    const short mode = GetCamMode();

    if (mode == CAM_TOPDOWN1 || mode == CAM_TOPDOWN2 || mode == CAM_TOPDOWNPED)
        return false;

    if (mode == CAM_FIRSTPERSON && FindPlayerVehicle())
    {
        CPad* pad = CPad__GetPad(0);

        if (pad && (CPad__GetLookBehindForCar(pad) || CPad__GetLookLeft(pad) || CPad__GetLookRight(pad)))
            return false;
    }

    return true;
}

// the modelling matrix of the camera the game draws the world with, it is the
// matrix of the frame the camera is attached to
static RwMatrix* GetCameraMatrix()
{
    const uint8_t* camera = *(uint8_t**)(Scene + 4);
    if (!camera)
        return nullptr;

    const uint8_t* frame = *(uint8_t**)(camera + 4);
    if (!frame)
        return nullptr;

    return (RwMatrix*)(frame + 0x10);
}

static bool IsParticleBlood(int id)
{
    switch (id)
    {
        case PARTICLE_BLOOD:
        case PARTICLE_BLOOD_SMALL:
        case PARTICLE_BLOOD_SPURT:
            return true;
    }

    return false;
}

static bool IsParticleSplash(int id)
{
    switch (id)
    {
        case PARTICLE_BOAT_SPLASH:
        case PARTICLE_CAR_SPLASH:
        case PARTICLE_PED_SPLASH:
        case PARTICLE_RAIN_SPLASH:
        case PARTICLE_RAIN_SPLASHUP:
        case PARTICLE_RAIN_SPLASH_BIGGROW:
        case PARTICLE_SPLASH:
            return true;
    }

    return false;
}

static float GetParticleDistance(int id)
{
    switch (id)
    {
        case PARTICLE_WHEEL_WATER:		return 5.0f;
        case PARTICLE_BLOOD:			return 5.0f;
        case PARTICLE_BLOOD_SMALL:		return 5.0f;
        case PARTICLE_BLOOD_SPURT:		return 5.0f;
        case PARTICLE_WATER:			return 20.0f;
        case PARTICLE_SPLASH:			return 10.0f;
        case PARTICLE_RAINDROP:			return 5.0f;
        case PARTICLE_RAINDROP_SMALL:		return 5.0f;
        case PARTICLE_RAIN_SPLASH:		return 5.0f;
        case PARTICLE_RAIN_SPLASH_BIGGROW:	return 5.0f;
        case PARTICLE_RAIN_SPLASHUP:		return 5.0f;
        case PARTICLE_WATERSPRAY:		return 20.0f;
        case PARTICLE_CAR_SPLASH:		return 5.0f;
        case PARTICLE_BOAT_SPLASH:		return 40.0f;
        case PARTICLE_BOAT_THRUSTJET:		return 20.0f;
        case PARTICLE_BOAT_WAKE:		return 20.0f;
        case PARTICLE_WATER_HYDRANT:		return 10.0f;
        case PARTICLE_WATER_CANNON:		return 20.0f;
        case PARTICLE_PED_SPLASH:		return 10.0f;
        case PARTICLE_RAINDROP_2D:		return 5.0f;
        default:				return 20.0f;
    }
}

// A particle the game adds. The ones that are water or blood put drops on the
// screen, the ones that are a splash keep them coming around the place the
// splash happened at.
static void AddDroplets(int particleType, RwV3d const& posn)
{
    RwV3d dist;
    RwV3dSub(&dist, (RwV3d*)&posn, &WaterDrops::ms_lastPos);
    const float len = RwV3dLength(&dist);

    if (len > GetParticleDistance(particleType))
        return;

    if (IsParticleSplash(particleType))
    {
        WaterDrops::RegisterSplash((RwV3d*)&posn, SPLASH_DISTANCE, SPLASH_DURATION);
        return;
    }

    const bool isBlood = IsParticleBlood(particleType);
    if (isBlood && !WaterDrops::bBloodDrops)
        return;

    WaterDrops::FillScreenMoving(1.0f / (len / 2.0f), isBlood);
}

// the hydrants of the map spray while the camera is near them
static void SprayHydrants()
{
    for (int i = 0; i < 8; i++)
    {
        AudioHydrant* hydrant = &audioHydrants[i];
        if (!hydrant->particleObject)
            continue;

        RwV3d dist;
        RwV3dSub(&dist, (RwV3d*)((uint8_t*)hydrant->particleObject + PLACEABLE_POSITION), &WaterDrops::ms_lastPos);

        if (RwV3dDotProduct(&dist, &dist) <= 40.0f)
            WaterDrops::FillScreenMoving(1.0f);
    }
}

// ---------------------------------------------------------------------------
// The functions of the game the drops hang on
// ---------------------------------------------------------------------------

// CRenderer::RenderEffects, the last thing the world is drawn with
static injector::hook_back<void(*)()> renderEffects;
static void RenderEffectsHook()
{
    renderEffects.fun();

    const RwMatrix* matrix = GetCameraMatrix();
    if (!matrix)
        return;

    WaterDrops::right = matrix->right;
    WaterDrops::up = matrix->up;
    WaterDrops::at = matrix->at;
    WaterDrops::pos = matrix->pos;

    // the rain of the game, the drops of the effect are gone where it does not
    // rain at all
    if (NoRain() || CWeather__Rain <= 0.0f)
        WaterDrops::ms_rainIntensity = 0.0f;
    else if (CameraSeesDrops())
        WaterDrops::ms_rainIntensity = CWeather__Rain;
    else
        WaterDrops::ms_rainIntensity = 0.0f;

    // CTimer::ms_fTimeStep counts in frames of 50 Hz, a second is 50 of them,
    // and the effect wants seconds per frame
    timeStepSeconds = CTimer__ms_fTimeStep / 50.0f;

    Xrd::Init(XRD_DEVICE_RENDERER, *ppRwD3DDevice);
    WaterDrops::Process();

    if (!CCutsceneMgr__ms_running)
    {
        WaterDrops::Render();
        SprayHydrants();
    }
}

// Run during game initialization, after the original lifecycle call.
static void InitialiseWaterDrops()
{
    auto device = static_cast<IDirect3DDevice8*>(*ppRwD3DDevice);
    if (!device || FAILED(device->TestCooperativeLevel())) return;
    if (!Xrd::Init(XRD_DEVICE_RENDERER, device)) return;
    WaterDrops::Init();

}

// the game starts a new game or a new save, the drops of the old one are gone
#define RESET_HOOK(n) \
    static injector::hook_back<void(*)()> resetCall##n; \
    static void ResetHook##n() { resetCall##n.fun(); WaterDrops::Reset(); }

static injector::hook_back<void(*)()> resetCall1;
static void ResetHook1() { resetCall1.fun(); WaterDrops::Reset(); InitialiseWaterDrops(); }
static injector::hook_back<void(*)()> resetCall2;
static void ResetHook2() { resetCall2.fun(); WaterDrops::Reset(); InitialiseWaterDrops(); }
RESET_HOOK(3)
RESET_HOOK(4)
RESET_HOOK(5)

// CPlaceable::AddParticle, in the two forms the game has of it
static injector::hook_back<void(__cdecl*)(int, RwV3d const&, RwV3d const&, void*, float, int, int, int, int)> addParticle1;
static void __cdecl AddParticleHook1(int particleType, RwV3d const& posn, RwV3d const& direction, void* entity, float size, int rotationSpeed, int rotation, int startFrame, int lifeSpan)
{
    addParticle1.fun(particleType, posn, direction, entity, size, rotationSpeed, rotation, startFrame, lifeSpan);
    AddDroplets(particleType, posn);
}

static injector::hook_back<void(__cdecl*)(int, RwV3d const&, RwV3d const&, void*, float, RwRGBA const&, int, int, int, int)> addParticle2;
static void __cdecl AddParticleHook2(int particleType, RwV3d const& posn, RwV3d const& direction, void* entity, float size, RwRGBA const& color, int rotationSpeed, int rotation, int startFrame, int lifeSpan)
{
    addParticle2.fun(particleType, posn, direction, entity, size, color, rotationSpeed, rotation, startFrame, lifeSpan);
    AddDroplets(particleType, posn);
}

// The game jumps to the code of a splash from here and keeps the object the
// splash belongs to in ebp, which is the argument the call below gets, see the
// original effect.
uintptr_t splashBreak = 0;

static void __cdecl RegisterSplashFromEbp(void* entity)
{
    WaterDrops::RegisterSplash((RwV3d*)((uint8_t*)entity + PLACEABLE_POSITION), SPLASH_DISTANCE, SPLASH_DURATION);
}

static void(__cdecl* pRegisterSplashFromEbp)(void*) = RegisterSplashFromEbp;

static void __declspec(naked) SplashHook()
{
    __asm
    {
        push	ebp
        call	dword ptr[pRegisterSplashFromEbp]
        pop	ebp
        mov	eax, splashBreak
        jmp	eax
    }
}

static void FindGame()
{
    CTimer__ms_fTimeStep.SetAddress(*hook::get_pattern<float*>("D8 0D ? ? ? ? D8 E9 DD D1", 2));
    CWeather__Rain.SetAddress(*hook::get_pattern<float*>("74 72 D9 05 ? ? ? ? D8 DA", 4));
    CCutsceneMgr__ms_running.SetAddress(*hook::get_pattern<bool*>("59 75 43 80 3D ? ? ? ? 00", 5));
    TheCamera = *hook::get_pattern<uint8_t*>("83 C4 0C B9 ? ? ? ? 53 E8", 4);
    Scene = *hook::get_pattern<uint8_t*>("85 C0 59 A3 ? ? ? ? 75 1C", 4);
    ppRwD3DDevice = *hook::get_pattern<void**>("5F 5E 5B C3 A1 ? ? ? ? 53", 5);
    audioHydrants = *hook::get_pattern<AudioHydrant*>("83 3C ED ? ? ? ? FB 75 3E", 3);

    CCullZones__CamNoRain = (decltype(CCullZones__CamNoRain))hook::get_pattern("30 C0 C3 00 00 00 00 00 00 00 00 00 00 00 00 00 A1 ? ? ? ? C3", -0x30);
    CCullZones__PlayerNoRain = (decltype(CCullZones__PlayerNoRain))hook::get_pattern("00 00 68 00 02 00 00", -0x2E);
    FindPlayerVehicle = (decltype(FindPlayerVehicle))hook::get_pattern("8B 81 10 03 00 00 C3", -0x1E);
    CPad__GetPad = (decltype(CPad__GetPad))hook::get_pattern("C3 80 B9 DF 00 00 00 00", -0xF);
    CPad__GetLookBehindForCar = (decltype(CPad__GetLookBehindForCar))hook::get_pattern("66 83 79 0E 00 74 09", -0x12);
    CPad__GetLookLeft = (decltype(CPad__GetLookLeft))hook::get_pattern("31 D2 66 83 79 0E 00", -0x19);
    CPad__GetLookRight = (decltype(CPad__GetLookRight))hook::get_pattern("31 D2 66 83 79 0A 00", -0x19);
}

// makes the calls at these places, counted from where the pattern is, go to the
// hook, and returns what the first of them called before
template<typename Function>
static Function* HookCalls(std::string_view pattern, std::initializer_list<ptrdiff_t> offsets, Function* hook)
{
    auto code = hook::get_pattern<uint8_t>(pattern);
    void* original = injector::GetBranchDestination(code + *offsets.begin()).get<void>();
    for (auto offset : offsets)
        injector::MakeCALL(code + offset, hook, true);
    return (Function*)original;
}

void Init()
{
    FindGame();
    WaterDrops::ReadSettings();
    // the effect moves with the time of the game, which is a value of its own,
    // see timeStepSeconds
    WaterDrops::fTimeStep = &timeStepSeconds;

    renderEffects.fun = injector::MakeCALL(hook::get_pattern("F6 C4 45 75 0F B9", -0x21), RenderEffectsHook, true).get();

    // The game releases its video memory here before every device reset. The
    // drops' render targets and buffers have to go with it, or the reset fails
    // and the device stays unusable.
    static auto releaseVideoMemory = safetyhook::create_mid(hook::get_pattern("55 74 69 8D 44 20 00", -0x9), [](SafetyHookContext&)
    {
        WaterDrops::Reset();
    });

    static void(*resetHooks[5])() = { ResetHook1, ResetHook2, ResetHook3, ResetHook4, ResetHook5 };
    // CGame::Initialise, CGame::ReInitGameObjectVariables, CGameLogic::Update
    void* resetCalls[5] =
    {
        hook::get_pattern("99 81 E2 FF 03 00 00", 0x40),
        hook::get_pattern("31 DB BD ? ? ? ? 89 E9 E8", -0xF),
        hook::get_pattern("83 C0 34 8D 54 24 0C", -0x37),
        hook::get_pattern("88 01 EB 06 50 E8", 0xA),
        hook::get_pattern("83 C0 34 8D 54 24 24", -0x37),
    };

    resetCall1.fun = injector::MakeCALL(resetCalls[0], resetHooks[0], true).get();
    resetCall2.fun = injector::MakeCALL(resetCalls[1], resetHooks[1], true).get();
    resetCall3.fun = injector::MakeCALL(resetCalls[2], resetHooks[2], true).get();
    resetCall4.fun = injector::MakeCALL(resetCalls[3], resetHooks[3], true).get();
    resetCall5.fun = injector::MakeCALL(resetCalls[4], resetHooks[4], true).get();

    auto splashLoopEnd = hook::get_pattern<uint8_t>("E9 ? ? ? ? C7 45 60 14 00 00 00");
    splashBreak = (uintptr_t)injector::GetBranchDestination(splashLoopEnd).get<void>();
    injector::MakeRelativeOffset(splashLoopEnd + 1, (void*)SplashHook, 4, true);

    // the particles of the game, the ones commented out in the original are
    // the rain, which the effect already handles on its own
    addParticle1.fun = HookCalls("6A 00 52 50 6A 06 E8", { 6 }, AddParticleHook1);	// blood spurt
    HookCalls("50 6A 04 DD D8 E8", { 5 }, AddParticleHook1);	// blood
    HookCalls("6A 04 E8 ? ? ? ? FE 44 24 2C", { 2 }, AddParticleHook1);	// blood
    HookCalls("C7 44 24 48 8F C2 F5 3C", { 8, 0x548 }, AddParticleHook1);	// blood small
    HookCalls("D9 94 24 2C 01 00 00", { -0x11F, 0x19 }, AddParticleHook1);	// rain splash
    HookCalls("6A 26 E8 ? ? ? ? 43 83 C4 24", { 2 }, AddParticleHook1);	// boat splash
    HookCalls("57 50 6A 05 E8 ? ? ? ? FE C3", { 4 }, AddParticleHook1);	// blood small
    HookCalls("83 C4 24 8D 54 24 74", { -0xC, 0x1B, 0x42, 0xCF, 0x151 }, AddParticleHook1);	// blood
    HookCalls("6A 00 50 55 6A 05 E8", { 6, 0xEA }, AddParticleHook1);	// blood small
    HookCalls("6A 05 E8 ? ? ? ? 83 C4 24", { 2 }, AddParticleHook1);	// blood small
    HookCalls("55 6A 01 6A 0C E8", { -0x26 }, AddParticleHook1);	// blood
    HookCalls("6A 04 D9 5C 24 78 E8", { 6, 0x1A5 }, AddParticleHook1);	// blood, boat splash

    addParticle2.fun = HookCalls("8D AC 24 AC 02 00 00", {
        -0x39B, -0x1C7, 0xD, 0x1B7, 0x390, 0x4F7, 0x658, 0x794, 0xA3E, 0xC08,
        0xDD2, 0xF7E, 0x1130, 0x126C, 0x13A2, 0x14B3
    }, AddParticleHook2);	// car splash
    HookCalls("D8 84 24 D4 00 00 00 57", { 0x1D }, AddParticleHook2);	// rain splash big grow
    HookCalls("6A 00 51 50 6A 2C E8", { 6 }, AddParticleHook2);	// ped splash
    HookCalls("6A 00 52 50 6A 2C E8", { -0x473, 6 }, AddParticleHook2);	// rain splash big grow, ped splash
    HookCalls("6A 00 56 50 6A 28 E8", { -0x148, -0x37, 6, 0x98, 0x1A9 }, AddParticleHook2);	// boat thrust jet, car splash, boat wake, boat splash
    HookCalls("83 C4 28 6A 01 DD D9", { -0x45, -0x15, 0x24A, 0x27A }, AddParticleHook2);	// car splash, boat splash
}

extern "C" __declspec(dllexport) void InitializeASI()
{
    std::call_once(CallbackHandler::flag, []()
    {
        RegisterOldPluginCheck();
        CallbackHandler::RegisterCallback(Init);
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
