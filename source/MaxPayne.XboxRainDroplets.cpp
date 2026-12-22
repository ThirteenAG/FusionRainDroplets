// Direct3D 8, the API this game uses
#define XRD_ENABLE_D3D8
#include "xrd/xrd.h"
#include <unordered_map>

// It snows where the levels place snowfall particle systems, snowstorm_*, *_snowfall_* and the
// others of data\database\particles\particles.txt. The camera is in the snow while particles of one
// of them fall close to it and nothing but the sky is above it. The flakes are drawn over the game
// view once it is rendered, before the HUD.

IDirect3DDevice8* pDevice = nullptr;

namespace P_BaseObject
{
    // Points are transformed as p * M by three rows of axes, then the position
    constexpr ptrdiff_t OBJECT_TO_WORLD = 0x5C;
    constexpr ptrdiff_t SCENE = 0xE8; // P_Scene*, null while it isn't in one

    void(__fastcall* calculateObjectToWorldMatrix)(void* _this, void* edx) = nullptr;

    const float(&GetObjectToWorld(uint8_t* pObject))[4][3]
    {
        calculateObjectToWorldMatrix(pObject, nullptr); // when it isn't up to date
        return *(float(*)[4][3])(pObject + OBJECT_TO_WORLD);
    }
}

RwV3d Transform(const RwV3d& v, const float(&m)[4][3])
{
    return
    {
        v.x * m[0][0] + v.y * m[1][0] + v.z * m[2][0] + m[3][0],
        v.x * m[0][1] + v.y * m[1][1] + v.z * m[2][1] + m[3][1],
        v.x * m[0][2] + v.y * m[1][2] + v.z * m[2][2] + m[3][2],
    };
}

// Back from the space the matrix leads to
RwV3d TransformBack(const RwV3d& v, const float(&m)[4][3])
{
    float x = v.x - m[3][0], y = v.y - m[3][1], z = v.z - m[3][2];
    return
    {
        x * m[0][0] + y * m[0][1] + z * m[0][2],
        x * m[1][0] + y * m[1][1] + z * m[1][2],
        x * m[2][0] + y * m[2][1] + z * m[2][2],
    };
}

namespace X_LevelRuntimeCamera
{
    constexpr ptrdiff_t TRANSFORM = 0x30; // in the space of the room it is in, laid out like P_BaseObject's
    constexpr ptrdiff_t ROOM = 0x60;      // X_LevelRuntimeRoom*
}

// A level is a set of closed rooms joined by exits, each with a collision tree of its own. The sky is
// a surface of the outdoor rooms like their walls, with a material that shows the skybox. Every room has
// a space of its own.
namespace Level
{
    struct Collision
    {
        RwV3d Normal;
        RwV3d Position;
        void* pHalfSpace;
        uint32_t unknown[2];
        uint8_t* pPolygon;
    };

    enum
    {
        // X_LevelRuntimeRoom
        ROOM_CONTAINER = 0x04,      // X_LevelRuntimeRoomContainer*
        ROOM_DB = 0x08,             // X_LevelDBImportRoom*
        ROOM_EXITS = 0x10,          // vector of X_LevelDBExit*, its end follows
        ROOM_UP = 0x50,             // up of the world in the space of the room

        CONTAINER_ROOMS = 0x08,     // array of X_LevelRuntimeRoom*

        // X_LevelDBImportRoom
        DB_ROOM_INDEX = 0x184,
        DB_ROOM_COLLISION = 0x188,  // X_LevelDBImportBSP*

        // X_LevelDBExit
        EXIT_TRANSFORMATION = 0x24, // to the space of the room it leads to
        EXIT_DESTINATION = 0x80,    // X_LevelDBImportRoom*

        POLYGON_MATERIAL = 0x40,
        MATERIAL_IS_SKYBOX = 0x29,
    };

    // X_LevelDBImportBSP::findSphereCollision, 0 when nothing is in the way
    int(__fastcall* findSphereCollision)(void* pTree, void* edx, Collision* pCollision, const RwV3d* pFrom, const RwV3d* pTo, float fRadius, const uint32_t* pMask, int nFlags) = nullptr;

    // X_LevelRuntimeObjectBase::isLineInExit
    bool(__fastcall* isLineInExit)(const RwV3d* pFrom, const RwV3d* pTo, void* pExit) = nullptr;

    // The first surface on a line that starts in a room, followed through the exits it leaves by
    uint8_t* FindPolygon(uint8_t* pRoom, RwV3d from, RwV3d to, int nExits = 0)
    {
        constexpr float RADIUS = 0.01f;
        constexpr uint32_t EVERYTHING = 0xFFFFFFFF;
        constexpr int MAX_EXITS = 16;

        auto pDBRoom = *(uint8_t**)(pRoom + ROOM_DB);
        Collision collision = {};
        uint8_t* pPolygon = nullptr;
        if (findSphereCollision(*(void**)(pDBRoom + DB_ROOM_COLLISION), nullptr, &collision, &from, &to, RADIUS, &EVERYTHING, 0))
        {
            pPolygon = collision.pPolygon;
            to = collision.Position;
        }

        if (nExits < MAX_EXITS)
        {
            for (auto ppExit = *(uint8_t***)(pRoom + ROOM_EXITS); ppExit != *(uint8_t***)(pRoom + ROOM_EXITS + sizeof(void*)); ++ppExit)
            {
                if (!isLineInExit(&from, &to, *ppExit))
                    continue;

                auto& transformation = *(const float(*)[4][3])(*ppExit + EXIT_TRANSFORMATION);
                auto pDestination = *(uint8_t**)(*ppExit + EXIT_DESTINATION);
                auto ppRooms = *(uint8_t***)(*(uint8_t**)(pRoom + ROOM_CONTAINER) + CONTAINER_ROOMS);
                auto pNextRoom = ppRooms[*(int*)(pDestination + DB_ROOM_INDEX)];
                if (auto pNextPolygon = FindPolygon(pNextRoom, Transform(from, transformation), Transform(to, transformation), nExits + 1))
                    return pNextPolygon;
            }
        }
        return pPolygon;
    }

    // Whether the sky is right above the camera, not a roof, a ceiling or a bridge
    bool IsUnderSky(uint8_t* pLevelCamera)
    {
        constexpr float HEIGHT = 500.0f;
        constexpr DWORD INTERVAL = 200;

        static bool bUnderSky = false;
        static DWORD nLastCheck = GetTickCount() - INTERVAL;
        if (GetTickCount() - nLastCheck < INTERVAL)
            return bUnderSky;
        nLastCheck = GetTickCount();

        auto pRoom = *(uint8_t**)(pLevelCamera + X_LevelRuntimeCamera::ROOM);
        auto& transform = *(const float(*)[4][3])(pLevelCamera + X_LevelRuntimeCamera::TRANSFORM);
        RwV3d from = { transform[3][0], transform[3][1], transform[3][2] };
        auto& up = *(const RwV3d*)(pRoom + ROOM_UP);
        auto pPolygon = FindPolygon(pRoom, from, { from.x + up.x * HEIGHT, from.y + up.y * HEIGHT, from.z + up.z * HEIGHT });
        return bUnderSky = pPolygon && *(*(uint8_t**)(pPolygon + POLYGON_MATERIAL) + MATERIAL_IS_SKYBOX);
    }
}

namespace Snow
{
    // A snowfall particle system of the level
    struct Volume
    {
        float fIntensity;
        RwV3d Camera;    // in the space of the system
        DWORD nRendered; // when it was last in a scene the game renders
        DWORD nNear;     // when one of its particles was last close to the camera
    };

    // The flakes of thin snowfall are far apart: with a shorter reach or time it would come and go
    constexpr float NEAR_DISTANCE = 8.0f;
    constexpr DWORD NEAR_TIME = 1500;
    constexpr DWORD RENDERED_TIME = 400;

    std::unordered_map<uint8_t*, Volume> Volumes;

    // How hard it snows in a particle system, 0 for the ones that aren't snow falling, like the
    // snow the cars of the tenements throw up
    float GetIntensity(const char* szName)
    {
        std::string name(szName);
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        if (name.find("snow") == std::string::npos || name.starts_with("mercedes_"))
            return 0.0f;
        if (name.starts_with("snowstorm") || name.starts_with("snow_blizzard"))
            return 1.0f;
        if (name.starts_with("medium_") || name.find("fast") != std::string::npos || name.starts_with("nightmare"))
            return 0.7f;
        return 0.4f; // slow_snowfall_*, outside_snow, and the twister and whirl of snow
    }

    void Track(uint8_t* pSystem, float fIntensity)
    {
        Volumes[pSystem] = { fIntensity, {}, GetTickCount() - NEAR_TIME, GetTickCount() - NEAR_TIME };
    }

    // How hard it snows at the camera
    float GetIntensityAtCamera()
    {
        float fIntensity = 0.0f;
        for (auto& [pSystem, volume] : Volumes)
        {
            if (GetTickCount() - volume.nNear < NEAR_TIME)
                fIntensity = (std::max)(fIntensity, volume.fIntensity);
        }
        return fIntensity;
    }
}

namespace P_Scene
{
    // The rooms in sight are rendered in scenes of their own, with their objects moved to the space of the
    // room the camera is in, where the camera is too
    SafetyHookInline shRender = {};
    void __fastcall render(uint8_t* _this, void* edx, uint8_t* pCamera)
    {
        if (WaterDrops::bEnabled)
        {
            for (auto& [pSystem, volume] : Snow::Volumes)
            {
                if (*(uint8_t**)(pSystem + P_BaseObject::SCENE) != _this)
                    continue;

                auto& camera = P_BaseObject::GetObjectToWorld(pCamera);
                volume.Camera = TransformBack({ camera[3][0], camera[3][1], camera[3][2] }, P_BaseObject::GetObjectToWorld(pSystem));
                volume.nRendered = GetTickCount();
            }
        }
        shRender.unsafe_fastcall(_this, edx, pCamera);
    }
}

namespace P_ParticleSystemBase
{
    // Every update of a particle system hands its living particles over to be drawn, between
    // beginParticleDump and endParticleDump, with addParticle. They are in the space of the room the
    // system is in, and so is the system itself until the room is rendered.
    uint8_t* pDumping = nullptr;
    Snow::Volume* pDumpingVolume = nullptr;
    RwV3d Camera = {};

    SafetyHookInline shBeginParticleDump = {};
    void __fastcall beginParticleDump(uint8_t* _this, void* edx)
    {
        shBeginParticleDump.unsafe_fastcall(_this, edx);

        pDumping = nullptr;
        if (!WaterDrops::bEnabled)
            return;

        auto it = Snow::Volumes.find(_this);
        if (it != Snow::Volumes.end() && GetTickCount() - it->second.nRendered < Snow::RENDERED_TIME)
        {
            pDumping = _this;
            pDumpingVolume = &it->second;
            Camera = Transform(pDumpingVolume->Camera, P_BaseObject::GetObjectToWorld(_this));
        }
    }

    // P_ParticleBuffer::ParticleData starts with the position
    SafetyHookInline shAddParticle = {};
    void __fastcall addParticle(uint8_t* _this, void* edx, const float* pParticle)
    {
        if (_this == pDumping)
        {
            RwV3d distance = { pParticle[0] - Camera.x, pParticle[1] - Camera.y, pParticle[2] - Camera.z };
            if (RwV3dDotProduct(&distance, &distance) < Snow::NEAR_DISTANCE * Snow::NEAR_DISTANCE)
            {
                // one is enough
                pDumpingVolume->nNear = GetTickCount();
                pDumping = nullptr;
            }
        }
        shAddParticle.unsafe_fastcall(_this, edx, pParticle);
    }

    void Forget(uint8_t* pSystem)
    {
        if (pSystem == pDumping)
            pDumping = nullptr;
        Snow::Volumes.erase(pSystem);
    }

    SafetyHookInline shDestructor = {};
    void __fastcall destructor(uint8_t* _this, void* edx)
    {
        Forget(_this);
        shDestructor.unsafe_fastcall(_this, edx);
    }
}

// The particle systems of particles.txt are handed out by name
namespace X_ParticleSystemImplementation
{
    SafetyHookInline shGetParticleSystem = {};
    uint8_t* __stdcall getParticleSystem(const char* szName, const char* szMaterial)
    {
        auto pSystem = shGetParticleSystem.unsafe_stdcall<uint8_t*>(szName, szMaterial);
        if (pSystem)
        {
            P_ParticleSystemBase::Forget(pSystem);
            if (float fIntensity = szName ? Snow::GetIntensity(szName) : 0.0f; fIntensity > 0.0f)
                Snow::Track(pSystem, fIntensity);
        }
        return pSystem;
    }

    SafetyHookInline shFreeParticleSystem = {};
    void __stdcall freeParticleSystem(uint8_t* pSystem)
    {
        P_ParticleSystemBase::Forget(pSystem);
        shFreeParticleSystem.unsafe_stdcall(pSystem);
    }
}

namespace MaxPayne_GameMode
{
    enum
    {
        TIME_UPDATE = 0x57,            // X_TimeUpdate, what X_ModeBase::getTimeUpdate returns
        VIEW_RENDERED = 0xEE,          // set when renderMode renders the game view
        LEVEL_RUNTIME_CAMERA = 0x1074, // X_LevelRuntimeCamera*
        PAUSED = 0x12CE,               // quickload/quicksave prompts
    };

    // X_TimeUpdate::getRelativeTime
    constexpr ptrdiff_t RELATIVE_TIME = TIME_UPDATE + 4;

    // MaxFX is Y up and its cameras look down Z, the effect is Z up, and the right of the
    // RenderWare camera it was made for points to the left
    RwV3d ToEffect(const float* v, float fSign = 1.0f)
    {
        return { v[0] * fSign, v[2] * fSign, v[1] * fSign };
    }

    float fTimeStep = 0.0f;

    SafetyHookInline shRenderMode = {};
    void __fastcall renderMode(uint8_t* _this, void* edx)
    {
        shRenderMode.unsafe_fastcall(_this, edx);

        bool bReady = pDevice && P_BaseObject::calculateObjectToWorldMatrix;

        auto pLevelCamera = *(uint8_t**)(_this + LEVEL_RUNTIME_CAMERA);
        if (bReady && *(_this + VIEW_RENDERED) && pLevelCamera)
        {
            auto& camera = *(const float(*)[4][3])(pLevelCamera + X_LevelRuntimeCamera::TRANSFORM);

            WaterDrops::right = ToEffect(camera[0], -1.0f);
            WaterDrops::up = ToEffect(camera[1]);
            WaterDrops::at = ToEffect(camera[2]);
            WaterDrops::pos = ToEffect(camera[3]);

            // cuts of the camera and the change of space from room to room don't sweep the flakes away
            static uint8_t* pLastRoom = nullptr;
            auto pRoom = *(uint8_t**)(pLevelCamera + X_LevelRuntimeCamera::ROOM);
            RwV3d move;
            RwV3dSub(&move, &WaterDrops::pos, &WaterDrops::ms_lastPos);
            if (pRoom != pLastRoom || RwV3dDotProduct(&move, &move) > 3.0f * 3.0f)
                WaterDrops::ms_lastPos = WaterDrops::pos;
            pLastRoom = pRoom;

            // the snow can be close on the other side of a window or a roof
            float fIntensity = WaterDrops::bEnabled ? Snow::GetIntensityAtCamera() : 0.0f;
            WaterDrops::ms_rainIntensity = fIntensity > 0.0f && Level::IsUnderSky(pLevelCamera) ? fIntensity : 0.0f;

            // the flakes follow the time of the game, so they stop with it and slow down in bullet time
            fTimeStep = *(float*)(_this + RELATIVE_TIME);
            WaterDrops::isPaused = *(_this + PAUSED) != 0;

            // flakes of snow instead of drops of rain: the game has no rain
            WaterDrops::SetSnow(true);

            Xrd::Init(XRD_DEVICE_RENDERER, pDevice);
            WaterDrops::Process();
            if (WaterDrops::ms_numDrops > 0)
            {
                // the game view is done with its scene by now
                bool bScene = SUCCEEDED(pDevice->BeginScene());
                WaterDrops::Render();
                if (bScene)
                    pDevice->EndScene();
            }
        }
    }
}

// MaxPayne_GameMode::renderMode
constexpr auto RenderModePattern = "6A FF 68 ? ? ? ? 64 A1 00 00 00 00 50 64 89 25 00 00 00 00 83 EC 20 53 56 8B F1 68 ? ? ? ? 8D 4C 24 20 FF 15 ? ? ? ? 33 DB 8B CE 89 5C 24 30 88 9E EE 00 00 00";

void Init()
{
    WaterDrops::ReadSettings();
    WaterDrops::fTimeStep = &MaxPayne_GameMode::fTimeStep;

    auto pattern = hook::pattern(RenderModePattern);
    MaxPayne_GameMode::shRenderMode = safetyhook::create_inline(pattern.get_first(), MaxPayne_GameMode::renderMode); //0x44EC60

    pattern = hook::pattern("8B 44 24 14 53 56 8B F1 8B 08 33 C0 89 4E 24 A3");
    Level::findSphereCollision = (decltype(Level::findSphereCollision))pattern.get_first(); //0x5C05F0

    pattern = hook::pattern("55 8B EC 83 EC 3C 89 55 F4 8B 02 89 4D F8 8B 4A 04 8B 52 08");
    Level::isLineInExit = (decltype(Level::isLineInExit))pattern.get_first(); //0x643A40

    pattern = hook::pattern("6A FF 68 ? ? ? ? 64 A1 00 00 00 00 50 64 89 25 00 00 00 00 83 EC 0C 53 55 56 57 68 ? ? ? ? 8D 4C 24 14 FF 15 ? ? ? ? 8A 0D");
    X_ParticleSystemImplementation::shGetParticleSystem = safetyhook::create_inline(pattern.get_first(), X_ParticleSystemImplementation::getParticleSystem); //0x673530

    pattern = hook::pattern("64 A1 00 00 00 00 8A 0D ? ? ? ? 6A FF 68 ? ? ? ? 50 64 89 25 00 00 00 00 83 EC 0C 53 55 B8 01 00 00 00 84 C8 56 57 75 30 8A D9 0A D8 88 1D");
    X_ParticleSystemImplementation::shFreeParticleSystem = safetyhook::create_inline(pattern.get_first(), X_ParticleSystemImplementation::freeParticleSystem); //0x673B80
}

namespace P_D3D
{
    constexpr ptrdiff_t DEVICE = 0xD0; // IDirect3DDevice8*

    // Everything the effect holds on the device, the Direct3D 9 device under a d3d8to9 wrapper among it, is
    // given back before the game releases the device: a device kept alive by it can't be replaced by a new
    // fullscreen one.
    void ReleaseDevice()
    {
        WaterDrops::Reset();
        Xrd::Shutdown();
        pDevice = nullptr;
    }

    // DRV_freeMode releases the device for video mode changes and quitting
    SafetyHookInline shFreeMode = {};
    void __fastcall DRV_freeMode(void* _this, void* edx)
    {
        ReleaseDevice();
        shFreeMode.unsafe_fastcall(_this, edx);
    }
}

safetyhook::MidHook GetDeviceHook = {};
safetyhook::MidHook ResetHook = {};
void InitE2_D3D8_DRIVER_MFC()
{
    auto pattern = hook::module_pattern(GetModuleHandle(L"e2_d3d8_driver_mfc"), "8B 86 ? ? ? ? 85 C0 74 0F 8B 50 38 8B 48 34");
    GetDeviceHook = safetyhook::create_mid(pattern.get_first(6), [](SafetyHookContext& regs)
    {
        pDevice = *(IDirect3DDevice8**)(regs.esi + P_D3D::DEVICE);
    });

    pattern = hook::module_pattern(GetModuleHandle(L"e2_d3d8_driver_mfc"), "8B 86 ? ? ? ? 8B 10 8D 8E ? ? ? ? 51 50 FF 52 38");
    ResetHook = safetyhook::create_mid(pattern.get_first(6), [](SafetyHookContext& regs)
    {
        WaterDrops::Reset();
    });

    // The exported entry of the function is hooked, not its body: other plugins look the body up by its bytes
    P_D3D::shFreeMode = safetyhook::create_inline(GetProcAddress(GetModuleHandle(L"e2_d3d8_driver_mfc"), "?DRV_freeMode@P_D3D@@UAEXXZ"), P_D3D::DRV_freeMode);
}

void InitE2MFC()
{
    auto e2mfc = GetModuleHandle(L"e2mfc");
    P_BaseObject::calculateObjectToWorldMatrix = (decltype(P_BaseObject::calculateObjectToWorldMatrix))GetProcAddress(e2mfc, "?calculateObjectToWorldMatrix@P_BaseObject@@IAEXXZ");
    P_Scene::shRender = safetyhook::create_inline(GetProcAddress(e2mfc, "?render@P_Scene@@QAEXPAVP_Camera@@@Z"), P_Scene::render);
    P_ParticleSystemBase::shBeginParticleDump = safetyhook::create_inline(GetProcAddress(e2mfc, "?beginParticleDump@P_ParticleSystemBase@@QAEXXZ"), P_ParticleSystemBase::beginParticleDump);
    P_ParticleSystemBase::shAddParticle = safetyhook::create_inline(GetProcAddress(e2mfc, "?addParticle@P_ParticleSystemBase@@QAEXABUParticleData@P_ParticleBuffer@@@Z"), P_ParticleSystemBase::addParticle);
    P_ParticleSystemBase::shDestructor = safetyhook::create_inline(GetProcAddress(e2mfc, "??1P_ParticleSystemBase@@UAE@XZ"), P_ParticleSystemBase::destructor);
}

extern "C" __declspec(dllexport) void InitializeASI()
{
    std::call_once(CallbackHandler::flag, []()
    {
        RegisterOldPluginCheck();
        // the executable is unpacked while it starts
        CallbackHandler::RegisterCallbackAtGetSystemTimeAsFileTime(Init, hook::pattern(RenderModePattern));
        CallbackHandler::RegisterCallback(L"E2MFC.dll", InitE2MFC);
        CallbackHandler::RegisterCallback(L"E2_D3D8_DRIVER_MFC.dll", InitE2_D3D8_DRIVER_MFC);
        CallbackHandler::RegisterModuleUnloadCallback(L"E2_D3D8_DRIVER_MFC.dll", []() { P_D3D::ReleaseDevice(); GetDeviceHook.reset(); ResetHook.reset(); P_D3D::shFreeMode.reset(); });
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
