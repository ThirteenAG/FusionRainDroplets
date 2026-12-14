#pragma once
#include <atomic>
#include <cmath>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

// The rain, the snow and the water on the lens in Grand Theft Auto V, shared by the Legacy and the Enhanced version.
// The game keeps everything that is needed in the update of its weather effects, once a frame: how hard it rains and
// snows, whether the sky above the camera is free and how far the camera is outside. The plugin copies that there, on
// the thread of the game, and the thread that draws the frame takes the copy.
namespace LensWeather
{
    // what the game decides about the lens in one update
    struct Frame
    {
        float rain = 0.0f;
        float snow = 0.0f;
        // the camera came out of the water since the last frame that was drawn
        bool surfaced = false;
        bool underwater = false;
        float timeStep = 0.0f;
        // the rows of the matrix of the camera
        RwV3d right{};
        RwV3d forward{};
        RwV3d up{};
        RwV3d pos{};
    };

    // What splashes onto the lens until the next frame that is drawn
    struct Splashes
    {
        // water that keeps coming: the spray of a hose or of a boat
        float spray = 0.0f;
        // one splash of water and one of blood
        float water = 0.0f;
        float blood = 0.0f;
    };

    // The particle effects of the game that wet the lens, by the start of their name; the first match counts. One that
    // starts splashes once, one that keeps playing sprays, both less with the distance to the camera.
    struct Effect
    {
        std::string_view name;
        float radius;
        float splash;
        float spray;
        bool blood;
    };
    inline constexpr Effect effects[] =
    {
        { "water_splash_ped_wade",    3.0f, 0.0f, 0.3f, false },
        { "water_splash_animal_wade", 3.0f, 0.0f, 0.3f, false },
        { "water_splash_ped_in",      5.0f, 0.5f, 0.0f, false },
        { "water_splash_ped_out",     5.0f, 0.5f, 0.0f, false },
        { "water_splash_ped",         5.0f, 0.0f, 0.0f, false },
        { "water_splash_",           10.0f, 2.0f, 0.5f, false },
        { "water_boat_entry",        10.0f, 2.0f, 0.0f, false },
        { "water_jetski_entry",      10.0f, 2.0f, 0.0f, false },
        { "water_boat_",             12.0f, 0.0f, 0.8f, false },
        { "water_jetski_",           12.0f, 0.0f, 0.8f, false },
        { "water_amph_",             12.0f, 0.0f, 0.8f, false },
        { "water_cannon_",            5.0f, 0.0f, 2.0f, false },
        { "exp_hydrant",              8.0f, 0.0f, 2.0f, false },
        { "ent_amb_fountain",         5.0f, 0.0f, 1.0f, false },
        { "ent_amb_waterfall_splash", 8.0f, 0.0f, 1.0f, false },
        { "ent_amb_wfall_s",          8.0f, 0.0f, 1.0f, false },
        { "ent_amb_rapid_",           6.0f, 0.0f, 0.5f, false },
        { "ent_amb_sprinkler_",       4.0f, 0.0f, 0.5f, false },
        { "blood_entry",              4.0f, 3.0f, 0.0f, true },
        { "blood_exit",               4.0f, 3.0f, 0.0f, true },
        { "blood_head",               4.0f, 3.0f, 0.0f, true },
        { "blood_shotgun",            4.0f, 3.0f, 0.0f, true },
        { "blood_stab",               4.0f, 2.0f, 0.0f, true },
        { "blood_melee",              3.0f, 1.0f, 0.0f, true },
        { "blood_hatchet",            4.0f, 2.0f, 0.0f, true },
        { "blood_chopper",            6.0f, 5.0f, 0.0f, true },
        { "blood_animal_maul",        4.0f, 3.0f, 0.0f, true },
        { "blood_shark_attack",       4.0f, 3.0f, 0.0f, true },
    };

    inline const Effect* FindEffect(std::string_view name)
    {
        for (const auto& effect : effects)
        {
            if (name.starts_with(effect.name))
                return &effect;
        }
        return nullptr;
    }

    inline std::mutex mutex;
    inline Frame current;
    inline Splashes splashes;
    // Whether there is something to do for the thread that draws: without rain and with a dry lens nothing is queued at
    // all. The first frame is always drawn, the effect loads its textures with it and not with the first rain.
    inline std::atomic<bool> falling = false;
    inline std::atomic<bool> wet = true;

    inline bool Needed()
    {
        return falling || wet || WaterDrops::ms_settingsChanged || WaterDrops::bForceRain;
    }

    // Everything of one update. Rain and snow are what falls on the camera, zero under cover.
    inline void Update(const Frame& next)
    {
        std::lock_guard lock(mutex);
        const bool surfaced = current.surfaced || (current.underwater && !next.underwater);
        current = next;
        current.surfaced = surfaced && !next.underwater;
        falling = next.rain > 0.0f || next.snow > 0.0f || current.surfaced || splashes.spray > 0.0f || splashes.water > 0.0f || splashes.blood > 0.0f;
    }

    // What hits the camera in this update. Several at once don't add up, the strongest one counts.
    inline void Splash(const Splashes& next)
    {
        std::lock_guard lock(mutex);
        splashes.spray = (std::max)(splashes.spray, next.spray);
        splashes.water = (std::max)(splashes.water, next.water);
        splashes.blood = (std::max)(splashes.blood, next.blood);
        falling = true;
    }

    // Rain or snow, the one the weather has more of. While one turns into the other the lens keeps the kind it has until
    // the other is clearly ahead.
    inline float Precipitation(const Frame& frame)
    {
        constexpr float margin = 0.05f;
        static bool snowing = false;
        if (frame.snow > frame.rain + margin)
            snowing = true;
        else if (frame.rain > frame.snow + margin)
            snowing = false;

        WaterDrops::SetSnow(snowing);
        return std::clamp(snowing ? frame.snow : frame.rain, 0.0f, 1.0f);
    }

    // One frame of the effect, on the thread that draws, with the target of the game set
    inline void Draw()
    {
        static float timeStep = 0.0f;
        Frame frame;
        Splashes splash;
        {
            std::lock_guard lock(mutex);
            frame = current;
            current.surfaced = false;
            splash = std::exchange(splashes, {});
        }

        timeStep = frame.timeStep;
        WaterDrops::fTimeStep = &timeStep;

        // The effect takes right as pointing to the left of the screen
        WaterDrops::right = { -frame.right.x, -frame.right.y, -frame.right.z };
        WaterDrops::at = frame.forward;
        WaterDrops::up = frame.up;
        WaterDrops::pos = frame.pos;
        WaterDrops::ms_rainIntensity = Precipitation(frame);

        // under water there is nothing on the lens, and the first frame above it is covered in drops
        if (frame.underwater)
        {
            WaterDrops::Clear();
            WaterDrops::ms_rainIntensity = 0.0f;
            splash = {};
        }

        WaterDrops::Process();

        constexpr float surfacedAmount = 15.0f;
        if (frame.surfaced)
            WaterDrops::FillScreenMoving(surfacedAmount);
        if (splash.spray > 0.0f)
            WaterDrops::FillScreenMovingRate(splash.spray);
        if (splash.water > 0.0f)
            WaterDrops::FillScreenMoving(splash.water);
        if (splash.blood > 0.0f && WaterDrops::bBloodDrops)
            WaterDrops::FillScreenMoving(splash.blood, true);

        WaterDrops::Render();
        wet = WaterDrops::ms_numDrops > 0 || !WaterDrops::ms_initialised;
    }
}

// The address a rip relative operand at p points to; after is the number of bytes of the instruction behind it
template <typename T>
inline T* Relative(uint8_t* p, ptrdiff_t after = 0)
{
    return reinterpret_cast<T*>(p + 4 + after + *reinterpret_cast<int32_t*>(p));
}

// What the plugins of both versions take from the game. The structures and the rules are the same in them, where things
// are and how a probe is started is not, and the plugin of the version fills that in.
namespace Game
{
    // the four reasons the game is paused for: a menu, the user, the window without focus and the device
    inline bool* pause[4] = {};
    inline float* timeStep = nullptr;
    // The camera the frame is drawn with. In the first person view of a vehicle the weather effects get the camera that
    // follows the vehicle instead.
    struct Camera
    {
        alignas(16) RwV3d right;
        alignas(16) RwV3d forward;
        alignas(16) RwV3d up;
        alignas(16) RwV3d pos;
    };
    static_assert(sizeof(Camera) == 0x40);
    inline Camera* camera = nullptr;
    // whether the camera is under water
    inline bool(*IsCameraUnderwater)() = nullptr;

    // of the object of the weather effects
    inline uint32_t rainOffset = 0;
    inline uint32_t snowOffset = 0;
    inline uint32_t skyProbesOffset = 0;
    constexpr size_t skyProbes = 5;

    // The camera effects of the game: what asked for each of them since their last update
    struct LensEffect
    {
        uint32_t name;
        float start;
        float level;
        float unused[3];
        bool requested;
    };
    static_assert(sizeof(LensEffect) == 0x1C);
    constexpr size_t lensWater = 2;

    // A ray through the world, tested by the game while it goes on with its frame: how it ended
    enum ProbeResult
    {
        ProbeMissed = 1,
        ProbeHit = 2,
    };
    // false when the probe was not started
    inline bool(*StartRoofProbe)(const __m128& from, const __m128& to, uint32_t include, uint32_t states) = nullptr;
    // true once the probe is done, it can be started again then
    inline bool(*GetRoofProbeResult)(int* result) = nullptr;

    // a particle effect of the world
    struct ParticleEffect
    {
        enum State
        {
            Playing = 2,
        };

        struct Rule
        {
            uint8_t unused[0x20];
            const char* name;
        };

        Rule* rule;
        uint8_t unused[0xC8];
        alignas(16) RwV3d pos;
        uint8_t unused2[0x34];
        int32_t state;
    };
    static_assert(offsetof(ParticleEffect, pos) == 0xD0 && offsetof(ParticleEffect, state) == 0x110);

    inline bool IsPaused()
    {
        return *pause[0] || *pause[1] || *pause[2] || *pause[3];
    }

    // Whether the camera is under the roof of a vehicle: in the first person view of a car and in a cutscene inside one.
    // The probes of the game into the sky start inside the body of the vehicle and don't hit it, so this one comes from
    // above the roof down to the camera.
    inline bool IsUnderVehicleRoof(const RwV3d& camera)
    {
        constexpr uint32_t vehicles = 0xC0;
        constexpr uint32_t states = 7;
        constexpr float height = 4.0f;
        static bool active = false;
        static bool covered = false;

        if (active)
        {
            int result = 0;
            if (!GetRoofProbeResult(&result))
                return covered;
            covered = result == ProbeHit;
        }

        const auto from = _mm_setr_ps(camera.x, camera.y, camera.z + height, 0.0f);
        const auto to = _mm_setr_ps(camera.x, camera.y, camera.z, 0.0f);
        active = StartRoofProbe(from, to, vehicles, states);
        return covered;
    }

    // The effects near the camera that splash: each one is remembered from its start for as long as it plays. The game
    // keeps them in a pool, so one that ended can be looked at until the game starts another one in its place.
    namespace Splashing
    {
        struct Playing
        {
            ParticleEffect* effect;
            ParticleEffect::Rule* rule;
            const LensWeather::Effect* kind;
            bool started;
        };
        inline std::mutex mutex;
        inline std::vector<Playing> playing;

        inline void Start(ParticleEffect* effect)
        {
            if (effect->rule == nullptr || effect->rule->name == nullptr)
                return;

            const auto kind = LensWeather::FindEffect(effect->rule->name);
            std::lock_guard lock(mutex);
            std::erase_if(playing, [&](const Playing& it) { return it.effect == effect; });
            if (kind != nullptr)
                playing.push_back({ effect, effect->rule, kind, false });
        }

        inline LensWeather::Splashes Update(const RwV3d& camera)
        {
            LensWeather::Splashes splashes;
            std::lock_guard lock(mutex);
            std::erase_if(playing, [&](Playing& it)
            {
                const auto& pos = it.effect->pos;
                const float distance = std::hypot(pos.x - camera.x, pos.y - camera.y, pos.z - camera.z);
                const float closeness = (std::max)(1.0f - distance / it.kind->radius, 0.0f);
                const float splash = it.started ? 0.0f : it.kind->splash * closeness;
                float& amount = it.kind->blood ? splashes.blood : splashes.water;
                amount = (std::max)(amount, splash);
                splashes.spray = (std::max)(splashes.spray, it.kind->spray * closeness);
                it.started = true;
                return it.effect->rule != it.rule || it.effect->state != ParticleEffect::Playing;
            });
            return splashes;
        }
    }

    // The update of the rain and the snow on the lens, once a frame on the thread of the game. The game decides about
    // them with all five probes from around the camera into the sky free of cover, scaled by how far the camera is
    // outside. Unlike the game, the drops don't wait for the camera to look up: a lens gets wet looking ahead too.
    inline void OnWeatherUpdate(uintptr_t weather, float outside)
    {
        LensWeather::Frame frame;
        frame.underwater = IsCameraUnderwater();
        frame.timeStep = *timeStep;
        frame.right = camera->right;
        frame.forward = camera->forward;
        frame.up = camera->up;
        frame.pos = camera->pos;

        frame.rain = *reinterpret_cast<float*>(weather + rainOffset) * outside;
        frame.snow = *reinterpret_cast<float*>(weather + snowOffset) * outside;
        bool covered = frame.underwater;
        for (size_t i = 0; i < skyProbes; i++)
        {
            if (*reinterpret_cast<bool*>(weather + skyProbesOffset + i))
                covered = true;
        }

        const auto splashes = Splashing::Update(frame.pos);
        const bool splashing = splashes.spray > 0.0f || splashes.water > 0.0f || splashes.blood > 0.0f;
        bool inVehicle = false;
        if (splashing || (!covered && (frame.rain > 0.0f || frame.snow > 0.0f)))
            inVehicle = IsUnderVehicleRoof(frame.pos);
        if (splashing && !inVehicle)
            LensWeather::Splash(splashes);

        covered |= inVehicle;
        if (covered)
        {
            frame.rain = 0.0f;
            frame.snow = 0.0f;
        }
        LensWeather::Update(frame);
    }

    // The update of the camera effects of the game, before it starts the ones that were asked for and forgets the
    // requests
    inline void OnLensEffectsUpdate(const LensEffect* effects)
    {
        const auto& water = effects[lensWater];
        if (water.requested)
            LensWeather::Splash({ .spray = water.level });
    }

    inline void OnEffectStart(ParticleEffect* effect)
    {
        Splashing::Start(effect);
    }
}
