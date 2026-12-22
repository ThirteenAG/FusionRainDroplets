// Direct3D 8, the API this game uses
#define XRD_ENABLE_D3D8
#include "xrd/xrd.h"
#include <unordered_map>

// It rains where the levels place rain particle systems, rain_heavy_*, rain_medium_* and
// rain_medium_rain_low_* of data\database\particles\level_particles.h. The camera is in the rain
// while particles of one of them fall close to it and nothing but the sky is above it.
// The drops are drawn over the game view once it is rendered, after the pain and bullet time
// warp of the screen and before the HUD.

IDirect3DDevice8* pDevice = nullptr;

namespace P_BaseObject
{
    // Points are transformed as p * M by three rows of axes, then the position
    constexpr ptrdiff_t OBJECT_TO_WORLD = 0x68;

    void(__fastcall* calculateObjectToWorldMatrix)(void* _this, void* edx) = nullptr;

    const float(&GetObjectToWorld(uint8_t* pObject))[4][3]
    {
        calculateObjectToWorldMatrix(pObject, nullptr); // when it isn't up to date
        return *(float(*)[4][3])(pObject + OBJECT_TO_WORLD);
    }
}

namespace X_LevelRuntimeCamera
{
    uint8_t* (__fastcall* getCamera)(void* _this, void* edx) = nullptr;
}

namespace X_LineSegment
{
    struct Object { uint32_t data[11]; };

    void* (__fastcall* construct)(Object* _this, void* edx, const float* pFrom, const float* pTo) = nullptr;
}

namespace X_LineSegmentTestResult
{
    struct Object { uint32_t data[8]; };

    void* (__fastcall* construct)(Object* _this, void* edx) = nullptr;
    bool(__fastcall* hasCollided)(const Object* _this, void* edx) = nullptr;
    int(__fastcall* getSurfaceMaterialIndex)(const Object* _this, void* edx) = nullptr;
}

namespace X_LineSegmentTest
{
    void* (__cdecl* getInstance)() = nullptr;
    void(__fastcall* findClosestPointOfCollision)(void* _this, void* edx, X_LineSegmentTestResult::Object* pResult, const X_LineSegment::Object* pSegment, uint32_t nInclude, uint32_t nExclude, const void* pIgnoredBody1, const void* pIgnoredBody2) = nullptr;
}

namespace X_SharedDB
{
    constexpr ptrdiff_t CONTAINER_MATERIALS = 0x08; // array of X_SharedDBSurfaceMaterial*

    void* (__cdecl* getInstance)() = nullptr;
    uint8_t* (__fastcall* getSurfaceMaterialContainer)(void* _this, void* edx) = nullptr;
    bool(__fastcall* isSkyBox)(void* pMaterial, void* edx) = nullptr;
}

namespace Level
{
    // Whether the sky is right above the camera, not a roof, a ceiling or a bridge. The sky is a surface
    // of the outdoor rooms like their walls, with a material that shows the skybox.
    bool IsUnderSky(const float* pCamera)
    {
        constexpr float HEIGHT = 500.0f;
        constexpr DWORD INTERVAL = 200;
        constexpr uint32_t ROOMS_AND_OBJECTS = 0x408; // what stops the crosshair, without characters

        static bool bUnderSky = false;
        static DWORD nLastCheck = GetTickCount() - INTERVAL;
        if (GetTickCount() - nLastCheck < INTERVAL)
            return bUnderSky;
        nLastCheck = GetTickCount();

        const float to[3] = { pCamera[0], pCamera[1] + HEIGHT, pCamera[2] };
        X_LineSegment::Object segment;
        X_LineSegment::construct(&segment, nullptr, pCamera, to);
        X_LineSegmentTestResult::Object result;
        X_LineSegmentTestResult::construct(&result, nullptr);
        X_LineSegmentTest::findClosestPointOfCollision(X_LineSegmentTest::getInstance(), nullptr, &result, &segment, ROOMS_AND_OBJECTS, 0, nullptr, nullptr);

        bUnderSky = false;
        // objects without materials have none
        int nMaterial = X_LineSegmentTestResult::hasCollided(&result, nullptr) ? X_LineSegmentTestResult::getSurfaceMaterialIndex(&result, nullptr) : -1;
        if (nMaterial != -1)
        {
            auto pContainer = X_SharedDB::getSurfaceMaterialContainer(X_SharedDB::getInstance(), nullptr);
            bUnderSky = X_SharedDB::isSkyBox((*(void***)(pContainer + X_SharedDB::CONTAINER_MATERIALS))[nMaterial], nullptr);
        }
        return bUnderSky;
    }
}

namespace X_ModeBase
{
    void* (__fastcall* getTimeUpdate)(void* _this, void* edx) = nullptr;
}

namespace X_TimeUpdate
{
    float(__fastcall* getRelativeTime)(void* _this, void* edx) = nullptr;
}

namespace Rain
{
    // A rain particle system of the level
    struct Volume
    {
        float fIntensity;
        DWORD nNear; // when one of its particles was last close to the camera
    };

    // The drops of thin rain are far apart: with a shorter reach or time it would come and go
    constexpr float NEAR_DISTANCE = 8.0f;
    constexpr DWORD NEAR_TIME = 1500;

    std::unordered_map<uint8_t*, Volume> Volumes;
    RwV3d Camera = {};

    // How hard it rains in a particle system, 0 for the ones that aren't rain falling. rain_hitting_*
    // are the splashes where rain hits the ground and other surfaces.
    float GetIntensity(const char* szName)
    {
        std::string name(szName);
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        if (!name.starts_with("rain_") || name.starts_with("rain_hitting"))
            return 0.0f;
        if (name.find("heavy") != std::string::npos)
            return 1.0f;
        if (name.find("low") != std::string::npos)
            return 0.4f;
        return 0.7f;
    }

    void Track(uint8_t* pSystem, float fIntensity)
    {
        Volumes[pSystem] = { fIntensity, GetTickCount() - NEAR_TIME };
    }

    // How hard it rains at the camera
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

namespace P_ParticleSystemBase
{
    // Every update of a particle system hands its living particles over to be drawn, between
    // beginParticleDump and endParticleDump, with addParticle
    uint8_t* pDumping = nullptr;
    Rain::Volume* pDumpingVolume = nullptr;

    SafetyHookInline shBeginParticleDump = {};
    void __fastcall beginParticleDump(uint8_t* _this, void* edx)
    {
        shBeginParticleDump.unsafe_fastcall(_this, edx);

        pDumping = nullptr;
        if (!WaterDrops::bEnabled)
            return;

        auto it = Rain::Volumes.find(_this);
        if (it != Rain::Volumes.end())
        {
            pDumping = _this;
            pDumpingVolume = &it->second;
        }
    }

    // P_ParticleBuffer::ParticleData starts with the position, which the rain has in the world
    SafetyHookInline shAddParticle = {};
    void __fastcall addParticle(uint8_t* _this, void* edx, const float* pParticle)
    {
        if (_this == pDumping)
        {
            RwV3d distance = { pParticle[0] - Rain::Camera.x, pParticle[1] - Rain::Camera.y, pParticle[2] - Rain::Camera.z };
            if (RwV3dDotProduct(&distance, &distance) < Rain::NEAR_DISTANCE * Rain::NEAR_DISTANCE)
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
        Rain::Volumes.erase(pSystem);
    }

    SafetyHookInline shDestructor = {};
    void __fastcall destructor(uint8_t* _this, void* edx)
    {
        Forget(_this);
        shDestructor.unsafe_fastcall(_this, edx);
    }
}

// The particle systems of particles.txt and level_particles.h are handed out by name
namespace X_ParticleSystemImplementation
{
    SafetyHookInline shGetParticleSystem = {};
    uint8_t* __fastcall getParticleSystem(void* _this, void* edx, const char* szName, const char* szMaterial)
    {
        auto pSystem = shGetParticleSystem.unsafe_fastcall<uint8_t*>(_this, edx, szName, szMaterial);
        if (pSystem)
        {
            P_ParticleSystemBase::Forget(pSystem);
            if (float fIntensity = szName ? Rain::GetIntensity(szName) : 0.0f; fIntensity > 0.0f)
                Rain::Track(pSystem, fIntensity);
        }
        return pSystem;
    }

    SafetyHookInline shFreeParticleSystem = {};
    void __fastcall freeParticleSystem(void* _this, void* edx, uint8_t* pSystem)
    {
        P_ParticleSystemBase::Forget(pSystem);
        shFreeParticleSystem.unsafe_fastcall(_this, edx, pSystem);
    }
}

namespace MP_GameMode
{
    enum
    {
        VIEW_RENDERED = 0x148,         // set when renderMode renders the game view
        LEVEL_RUNTIME_CAMERA = 0x10A0, // X_LevelRuntimeCamera*
        PAUSED = 0x12CE,               // quickload/quicksave prompts
    };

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

        bool bReady = pDevice && P_BaseObject::calculateObjectToWorldMatrix && X_LevelRuntimeCamera::getCamera &&
            X_LineSegmentTest::getInstance && X_SharedDB::getInstance && X_ModeBase::getTimeUpdate && X_TimeUpdate::getRelativeTime;

        auto pLevelCamera = *(uint8_t**)(_this + LEVEL_RUNTIME_CAMERA);
        if (bReady && *(_this + VIEW_RENDERED) && pLevelCamera)
        {
            auto& camera = P_BaseObject::GetObjectToWorld(X_LevelRuntimeCamera::getCamera(pLevelCamera, nullptr));
            Rain::Camera = { camera[3][0], camera[3][1], camera[3][2] };

            WaterDrops::right = ToEffect(camera[0], -1.0f);
            WaterDrops::up = ToEffect(camera[1]);
            WaterDrops::at = ToEffect(camera[2]);
            WaterDrops::pos = ToEffect(camera[3]);

            // cuts of the camera don't sweep the drops away
            RwV3d move;
            RwV3dSub(&move, &WaterDrops::pos, &WaterDrops::ms_lastPos);
            if (RwV3dDotProduct(&move, &move) > 3.0f * 3.0f)
                WaterDrops::ms_lastPos = WaterDrops::pos;

            // the rain can be close on the other side of a window or a roof
            float fIntensity = WaterDrops::bEnabled ? Rain::GetIntensityAtCamera() : 0.0f;
            WaterDrops::ms_rainIntensity = fIntensity > 0.0f && Level::IsUnderSky(camera[3]) ? fIntensity : 0.0f;

            // the drops follow the time of the game, so they stop with it and slow down in bullet time
            fTimeStep = X_TimeUpdate::getRelativeTime(X_ModeBase::getTimeUpdate(_this, nullptr), nullptr);
            WaterDrops::isPaused = *(_this + PAUSED) != 0;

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

// MP_GameMode::renderMode
constexpr auto RenderModePattern = "6A FF 68 ? ? ? ? 64 A1 00 00 00 00 50 64 89 25 00 00 00 00 83 EC 18 53 56 57 8B F1 68 ? ? ? ? 8D 4C 24 1C FF 15 ? ? ? ? 8B CE C7 44 24 2C 00 00 00 00 C6 86 48 01 00 00 00";

void Init()
{
    WaterDrops::ReadSettings();
    WaterDrops::fTimeStep = &MP_GameMode::fTimeStep;

    auto pattern = hook::pattern(RenderModePattern);
    MP_GameMode::shRenderMode = safetyhook::create_inline(pattern.get_first(), MP_GameMode::renderMode); //0x451B20
}

namespace P_D3D
{
    constexpr ptrdiff_t DEVICE = 0x100; // IDirect3DDevice8*

    // Everything the effect holds on the device, the Direct3D 9 device under a d3d8to9 wrapper among it, is
    // given back before the game releases the device: a device kept alive by it can't be replaced by a new
    // fullscreen one.
    void ReleaseDevice()
    {
        WaterDrops::Reset();
        Xrd::Shutdown();
        pDevice = nullptr;
    }
}

safetyhook::MidHook GetDeviceHook = {};
safetyhook::MidHook ResetHook = {};
safetyhook::MidHook FreeModeHook = {};
void InitE2_D3D8_DRIVER_MFC()
{
    auto pattern = hook::module_pattern(GetModuleHandle(L"e2_d3d8_driver_mfc"), "8B 86 ? ? ? ? 85 C0 74 0F 8B 50 50");
    GetDeviceHook = safetyhook::create_mid(pattern.get_first(6), [](SafetyHookContext& regs)
    {
        pDevice = *(IDirect3DDevice8**)(regs.esi + P_D3D::DEVICE);
    });

    pattern = hook::module_pattern(GetModuleHandle(L"e2_d3d8_driver_mfc"), "8B 86 ? ? ? ? 8B 10 8D 8E ? ? ? ? 51 50 FF 52 38");
    ResetHook = safetyhook::create_mid(pattern.get_first(6), [](SafetyHookContext& regs)
    {
        WaterDrops::Reset();
    });

    // DRV_freeMode releases the device for video mode changes and quitting: its mov eax, [esi+DEVICE] after deleteBuffers
    pattern = hook::module_pattern(GetModuleHandle(L"e2_d3d8_driver_mfc"), "8B 86 ? ? ? ? 85 C0 74 2A 8B 08 50 FF 51 08");
    FreeModeHook = safetyhook::create_mid(pattern.get_first(), [](SafetyHookContext& regs)
    {
        P_D3D::ReleaseDevice();
    });
}

void InitE2MFC()
{
    auto e2mfc = GetModuleHandle(L"e2mfc");
    P_BaseObject::calculateObjectToWorldMatrix = (decltype(P_BaseObject::calculateObjectToWorldMatrix))GetProcAddress(e2mfc, "?calculateObjectToWorldMatrix@P_BaseObject@@IAEXXZ");
    P_ParticleSystemBase::shBeginParticleDump = safetyhook::create_inline(GetProcAddress(e2mfc, "?beginParticleDump@P_ParticleSystemBase@@QAEXXZ"), P_ParticleSystemBase::beginParticleDump);
    P_ParticleSystemBase::shAddParticle = safetyhook::create_inline(GetProcAddress(e2mfc, "?addParticle@P_ParticleSystemBase@@QAEXABUParticleData@P_ParticleBuffer@@@Z"), P_ParticleSystemBase::addParticle);
    P_ParticleSystemBase::shDestructor = safetyhook::create_inline(GetProcAddress(e2mfc, "??1P_ParticleSystemBase@@UAE@XZ"), P_ParticleSystemBase::destructor);
}

void InitX_GameObjectsMFC()
{
    auto module = GetModuleHandle(L"X_GameObjectsMFC");
    X_LevelRuntimeCamera::getCamera = (decltype(X_LevelRuntimeCamera::getCamera))GetProcAddress(module, "?getCamera@X_LevelRuntimeCamera@@QAEPAVP_Camera@@XZ");
    X_ParticleSystemImplementation::shGetParticleSystem = safetyhook::create_inline(GetProcAddress(module, "?getParticleSystem@X_ParticleSystemImplementation@@UAEPAVX_ParticleSystem@@PBD0@Z"), X_ParticleSystemImplementation::getParticleSystem);
    X_ParticleSystemImplementation::shFreeParticleSystem = safetyhook::create_inline(GetProcAddress(module, "?freeParticleSystem@X_ParticleSystemImplementation@@UAEXPAVX_ParticleSystem@@@Z"), X_ParticleSystemImplementation::freeParticleSystem);
}

void InitX_PhysicalSimulationMFC()
{
    auto module = GetModuleHandle(L"X_PhysicalSimulationMFC");
    X_LineSegment::construct = (decltype(X_LineSegment::construct))GetProcAddress(module, "??0X_LineSegment@@QAE@ABV?$M_Vector3Template@M@@0@Z");
    X_LineSegmentTestResult::construct = (decltype(X_LineSegmentTestResult::construct))GetProcAddress(module, "??0X_LineSegmentTestResult@@QAE@XZ");
    X_LineSegmentTestResult::hasCollided = (decltype(X_LineSegmentTestResult::hasCollided))GetProcAddress(module, "?hasCollided@X_LineSegmentTestResult@@QBE_NXZ");
    X_LineSegmentTestResult::getSurfaceMaterialIndex = (decltype(X_LineSegmentTestResult::getSurfaceMaterialIndex))GetProcAddress(module, "?getSurfaceMaterialIndex@X_LineSegmentTestResult@@QBEHXZ");
    X_LineSegmentTest::findClosestPointOfCollision = (decltype(X_LineSegmentTest::findClosestPointOfCollision))GetProcAddress(module, "?findClosestPointOfCollision@X_LineSegmentTest@@QAEXPAVX_LineSegmentTestResult@@ABVX_LineSegment@@IIPBVX_RigidBody@@2@Z");
    X_LineSegmentTest::getInstance = (decltype(X_LineSegmentTest::getInstance))GetProcAddress(module, "?getInstance@X_LineSegmentTest@@SIPAV1@XZ");
}

void InitX_SharedDBMFC()
{
    auto module = GetModuleHandle(L"X_SharedDBMFC");
    X_SharedDB::getSurfaceMaterialContainer = (decltype(X_SharedDB::getSurfaceMaterialContainer))GetProcAddress(module, "?getSurfaceMaterialContainer@X_SharedDB@@QBEPBVX_SharedDBSurfaceMaterialContainer@@XZ");
    X_SharedDB::isSkyBox = (decltype(X_SharedDB::isSkyBox))GetProcAddress(module, "?isSkyBox@X_SharedDBSurfaceMaterial@@QBE_NXZ");
    X_SharedDB::getInstance = (decltype(X_SharedDB::getInstance))GetProcAddress(module, "?getInstance@X_SharedDB@@SIPAV1@XZ");
}

void InitX_ModesMFC()
{
    X_ModeBase::getTimeUpdate = (decltype(X_ModeBase::getTimeUpdate))GetProcAddress(GetModuleHandle(L"X_ModesMFC"), "?getTimeUpdate@X_ModeBase@@QBEABVX_TimeUpdate@@XZ");
}

void InitX_HelpersMFC()
{
    X_TimeUpdate::getRelativeTime = (decltype(X_TimeUpdate::getRelativeTime))GetProcAddress(GetModuleHandle(L"X_HelpersMFC"), "?getRelativeTime@X_TimeUpdate@@QBEMXZ");
}

extern "C" __declspec(dllexport) void InitializeASI()
{
    std::call_once(CallbackHandler::flag, []()
    {
        RegisterOldPluginCheck();
        CallbackHandler::RegisterCallbackAtGetSystemTimeAsFileTime(Init, hook::pattern(RenderModePattern));
        CallbackHandler::RegisterCallback(L"E2MFC.dll", InitE2MFC);
        CallbackHandler::RegisterCallback(L"E2_D3D8_DRIVER_MFC.dll", InitE2_D3D8_DRIVER_MFC);
        CallbackHandler::RegisterModuleUnloadCallback(L"E2_D3D8_DRIVER_MFC.dll", []() { P_D3D::ReleaseDevice(); GetDeviceHook.reset(); ResetHook.reset(); FreeModeHook.reset(); });
        CallbackHandler::RegisterCallback(L"X_GameObjectsMFC.dll", InitX_GameObjectsMFC);
        CallbackHandler::RegisterCallback(L"X_PhysicalSimulationMFC.dll", InitX_PhysicalSimulationMFC);
        CallbackHandler::RegisterCallback(L"X_SharedDBMFC.dll", InitX_SharedDBMFC);
        CallbackHandler::RegisterCallback(L"X_ModesMFC.dll", InitX_ModesMFC);
        CallbackHandler::RegisterCallback(L"X_HelpersMFC.dll", InitX_HelpersMFC);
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
