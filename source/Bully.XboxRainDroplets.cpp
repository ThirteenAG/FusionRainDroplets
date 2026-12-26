// Direct3D 9
#define XRD_ENABLE_D3D9
#include "xrd/xrd.h"

namespace Bully
{
    // The camera axes are the columns of the rotation matrix.
    struct Matrix
    {
        float rotation[3][3];
        RwV3d position;

        RwV3d Axis(int column) const
        {
            return { rotation[0][column], rotation[1][column], rotation[2][column] };
        }
    };

    enum Weather { Dry, Snow, Rain, Hurricane, Blizzard };
    struct Precipitation
    {
        void* vtable;
        void* emitter;
        Weather kind;
        bool sheltered;
        bool forcedSnow;
        float fade;
    };

    float strength, seconds;
    struct Emitter
    {
        Emitter* next;
        uint8_t* instance;
    };

    uint8_t** particleManager;

    const Matrix* Camera()
    {
        auto camera = *reinterpret_cast<uint8_t**>(0xC3CCF4);
        auto frame = camera ? *reinterpret_cast<uint8_t**>(camera + 320) : nullptr;
        return frame ? reinterpret_cast<const Matrix*>(frame + 20) : nullptr;
    }

    bool ChangingArea()
    {
        auto manager = reinterpret_cast<const uint8_t*>(0xBCC580);
        return *reinterpret_cast<const int*>(manager + 2148) ||
            *reinterpret_cast<const int*>(manager + 2152) || manager[2156] || manager[2157];
    }

    // The weather update passes the strength to the emitter before clearing
    // the wet road and rain values for winter.
    void WeatherUpdate(SafetyHookContext& regs)
    {
        strength = *reinterpret_cast<float*>(regs.esp + 4);
    }

    constexpr uint32_t Effect(const char* name)
    {
        uint32_t hash = 0;
        while (*name)
            hash = 131 * hash + *name++;
        return hash & 0x7FFFFFFF;
    }

    struct Spray
    {
        float water = 0.0f;
        float snow = 0.0f;
    };

    bool ClearLine(RwV3d from, RwV3d to)
    {
        constexpr int buildingsAndObjects = 1 | 8;
        return reinterpret_cast<bool(__cdecl*)(RwV3d*, RwV3d*, int)>(0x4617D0)(&from, &to, buildingsAndObjects);
    }

    bool UnderSchoolArch(RwV3d p)
    {
        // The masonry arches have collision on the pillars but none across
        // the opening. Limit the extra cover to the span below each gable.
        if (p.z < 5.0f || p.z > 13.0f)
            return false;

        auto span = [p](float x, float y, float halfWidth, float halfDepth)
        {
            return std::abs(p.x - x) <= halfWidth && std::abs(p.y - y) <= halfDepth;
        };
        return span(271.11f, -45.35f, 5.54f, 1.23f) || span(271.11f, -101.30f, 5.54f, 1.23f) ||
            span(209.01f, -34.24f, 1.23f, 5.54f) || span(209.01f, -111.70f, 1.23f, 5.54f) ||
            span(187.32f, -137.00f, 5.93f, 1.30f);
    }

    bool RoofAbove(RwV3d position)
    {
        // The weather emitter can test above the player instead of the camera.
        // Require some width on both axes to ignore wires and thin branches.
        auto blocked = [position](float x, float y)
        {
            auto p = position;
            p.x += x;
            p.y += y;
            return !ClearLine(p, { p.x, p.y, p.z + 100.0f });
        };
        return UnderSchoolArch(position) ||
            (blocked(0, 0) && (blocked(-0.45f, 0) || blocked(0.45f, 0)) &&
                (blocked(0, -0.45f) || blocked(0, 0.45f)));
    }

    struct Shelter
    {
        float remaining = 0;
        RwV3d last{};
        int clearSamples = 0;

        bool Covered(RwV3d position)
        {
            RwV3d delta;
            RwV3dSub(&delta, &position, &last);
            remaining -= seconds;
            if (remaining <= 0 || RwV3dDotProduct(&delta, &delta) >= 1.0f)
            {
                last = position;
                remaining = 0.15f;
                // Stop immediately and wait for two clear readings on exit.
                clearSamples = RoofAbove(position) ? 0 : (std::min)(clearSamples + 1, 2);
            }
            return clearSamples < 2;
        }
    };

    // The active emitters are still in the world list after the particle pass.
    // Count a spray only once per frame, even when
    // both wheels or several parts of a fountain emit at the same time.
    Spray NearbySpray(RwV3d camera)
    {
        Spray spray;
        auto manager = *particleManager;
        if (!manager)
            return spray;

        for (auto node = *reinterpret_cast<Emitter**>(manager + 20); node; node = node->next)
        {
            auto effect = node->instance;
            if (!effect || (*reinterpret_cast<uint16_t*>(effect + 84) & 0x700))
                continue;

            RwV3d delta;
            RwV3dSub(&delta, reinterpret_cast<RwV3d*>(effect + 44), &camera);
            const float distanceSq = RwV3dDotProduct(&delta, &delta);
            if (distanceSq > 100.0f)
                continue;

            auto definition = *reinterpret_cast<uint8_t**>(effect + 80);
            if (!definition)
                continue;

            Spray source;
            switch (*reinterpret_cast<uint32_t*>(definition + 24))
            {
            case Effect("SNOWPOOF"):
            case Effect("BIKEBRAKESNOW"):
                source.snow = 0.5f;
                break;
            case Effect("STEPSNOW"):
            case Effect("STEPSNOWLT"):
                if (distanceSq <= 25.0f)
                    source.snow = 0.05f;
                break;
            case Effect("SWIMRIPPLES"):
            case Effect("SWIMRIPPLESSTRONG"):
            case Effect("STEPSHALLOWWATER"):
            case Effect("TREADWATER"):
            case Effect("TREADWATER2"):
                if (distanceSq <= 25.0f)
                    source.water = 0.05f;
                break;
            case Effect("BIKEONBIGWET"):
            case Effect("BIKEONWET"):
            case Effect("SPLASHWATER"):
            case Effect("DUNKSPLASH"):
            case Effect("WB_SPLASH"):
            case Effect("WATERSPRAY"):
            case Effect("WATERFOUNTAINDIRTY"):
            case Effect("DRINKINGFOUNTAIN"):
            case Effect("SPRINKLER"):
            case Effect("SPRINKLERA"):
            case Effect("FIRESPRINKLER"):
                source.water = 0.5f;
                break;
            }
            if ((source.water > spray.water || source.snow > spray.snow) &&
                ClearLine(camera, *reinterpret_cast<RwV3d*>(effect + 44)))
            {
                spray.water = (std::max)(spray.water, source.water);
                spray.snow = (std::max)(spray.snow, source.snow);
            }
        }
        return spray;
    }

    void Reset(SafetyHookContext&)
    {
        WaterDrops::Reset();
        Xrd::Shutdown();
    }

    // The world filters have finished and the HUD pass is about to start.
    void Draw(SafetyHookContext&)
    {
        WaterDrops::ApplyChangedSettings();
        static Shelter shelter;
        const auto area = *reinterpret_cast<unsigned*>(0xBD1008);
        const auto outside = reinterpret_cast<const uint8_t*>(0x901DD0);
        if (!WaterDrops::bEnabled || ChangingArea() || area >= 64 || !outside[area] ||
            !*reinterpret_cast<void**>(0xC1AEA8) || *reinterpret_cast<void**>(0x20C8704))
        {
            shelter = {};
            if (WaterDrops::ms_numDrops)
                WaterDrops::Clear();
            return;
        }

        auto paused = reinterpret_cast<const uint8_t*>(0xC1A998);
        if (paused[0] || paused[1] || paused[2])
            return;

        auto camera = Camera();
        auto renderer = *reinterpret_cast<uint8_t**>(0x20E2380);
        if (!camera || !renderer || renderer[1272])
            return;
        auto device = *reinterpret_cast<IDirect3DDevice9**>(renderer + 164);
        if (!device)
            return;

        auto& weather = *reinterpret_cast<const Precipitation*>(0xC0F6B0);
        seconds = *reinterpret_cast<float*>(0xC1A9A4) * *reinterpret_cast<float*>(0xA14A54);
        const bool covered = shelter.Covered(camera->position) || (*reinterpret_cast<unsigned*>(0xCEFC18) & 8);
        const bool falling = !covered && weather.emitter && weather.kind != Dry;
        const bool flakes = weather.kind == Snow || weather.kind == Blizzard;
        auto spray = covered ? Spray{} : NearbySpray(camera->position);
        const bool snow = falling ? flakes : spray.snow > spray.water;
        const float amount = snow ? spray.snow : spray.water;
        if (!falling && !amount && !WaterDrops::ms_numDrops && !WaterDrops::bForceRain)
            return;

        if (!Xrd::Init(XRD_DEVICE_RENDERER, device))
            return;

        WaterDrops::right = camera->Axis(0);
        WaterDrops::up = camera->Axis(1);
        WaterDrops::at = camera->Axis(2);
        WaterDrops::pos = camera->position;
        if (falling || amount)
            WaterDrops::SetSnow(snow);
        WaterDrops::ms_rainIntensity = falling ? strength * weather.fade : 0.0f;
        const bool force = WaterDrops::bForceRain;
        WaterDrops::bForceRain = force && !covered;
        WaterDrops::Process();
        WaterDrops::bForceRain = force;
        if (amount > 0.0f)
            WaterDrops::FillScreenMovingRate(amount);
        WaterDrops::Render();
    }
}

void Init()
{
    WaterDrops::ReadSettings();
    WaterDrops::fTimeStep = &Bully::seconds;

    auto weather = hook::pattern("81 EC 90 00 00 00 53 56 8B F1 83 7E 08 00 0F 95 C3 84 DB");
    auto particle = hook::pattern("8B 0D ? ? ? ? 6A 00 E8 ? ? ? ? B9 80 75 CE 00 E8 ? ? ? ? 83 3D A8 AE C1 00 00");
    auto reset = hook::pattern("83 EC 10 53 55 56 8B D9 8B 8B C4 06 00 00 57 E8");
    auto hud = hook::pattern("83 EC 24 56 8B F1 80 7E 36 00 0F 84 ? ? ? ? 83 3D F8 CC C3 00 02");
    if (weather.size() != 1 || particle.size() != 1 || reset.size() != 1 || hud.size() != 1 ||
        GetModuleHandleW(nullptr) != reinterpret_cast<HMODULE>(0x400000))
    {
        MessageBoxW(nullptr, L"Unsupported version of Bully.exe.", L"Fusion Rain Droplets", MB_ICONERROR);
        return;
    }

    static auto weatherHook = safetyhook::create_mid(weather.get_first(), Bully::WeatherUpdate);
    Bully::particleManager = *particle.get_first<uint8_t**>(2);
    static auto resetHook = safetyhook::create_mid(reset.get_first(), Bully::Reset);
    static auto hudHook = safetyhook::create_mid(hud.get_first(), Bully::Draw);
    if (!weatherHook || !resetHook || !hudHook)
    {
        hudHook.reset();
        weatherHook.reset();
        resetHook.reset();
        MessageBoxW(nullptr, L"Could not install the weather and rendering hooks.", L"Fusion Rain Droplets", MB_ICONERROR);
    }
}

extern "C" __declspec(dllexport) void InitializeASI()
{
    std::call_once(CallbackHandler::flag, []()
    {
        RegisterOldPluginCheck();
        CallbackHandler::RegisterCallback(Init);
    });
}

BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH && !IsUALPresent())
        InitializeASI();
    return TRUE;
}
