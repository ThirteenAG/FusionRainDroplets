// Direct3D 11, the API this game uses
#define XRD_ENABLE_D3D11
#include "xrd/xrd.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <safetyhook.hpp>
#include <string_view>
#include <unordered_map>

// Sleeping Dogs: Definitive Edition. The time of day manager of the game says how hard it rains and the interior the
// camera is in keeps the rain of the game out. While it rains the game draws the world around the camera from straight
// above into a depth map, which stops its rain under roofs, bridges and awnings; the same map keeps the lens dry.
//
// The game records its frame on one thread and plays it on another. The drops are a callback among the commands of the
// frame, after the picture of the world is done and before the HUD and the menus.

struct Matrix44
{
    float m[4][4];

    // row vectors, the way the engine has them
    Matrix44 operator*(const Matrix44& other) const
    {
        Matrix44 result{};
        for (int row = 0; row < 4; row++)
        {
            for (int column = 0; column < 4; column++)
            {
                for (int i = 0; i < 4; i++)
                    result.m[row][column] += m[row][i] * other.m[i][column];
            }
        }
        return result;
    }
};

namespace Illusion
{
    struct TexturePlat
    {
        uint8_t pad[0x88];
        ID3D11Resource* mResource;
    };

    struct Texture
    {
        uint8_t pad[0x128];
        TexturePlat* mTexturePlat;
    };

    struct Target
    {
        uint8_t pad[0x40];
        Texture* mDepthTexture;
    };

    // The command of a frame that calls a function on the thread that draws
    constexpr int16_t CommandCallback = 17;
}

namespace UFG
{
    struct RenderContext
    {
        uint8_t pad[0x260];
        Illusion::Target* mHeightmapTarget;
        uint8_t pad268[0x35C - 0x268];
        bool mRenderWorld;
        uint8_t pad35D[0x3F0 - 0x35D];
        Matrix44 mMainWorldView;
    };
    static_assert(offsetof(RenderContext, mMainWorldView) == 0x3F0);

    struct TimeOfDayManager
    {
        uint8_t pad[0x34];
        float m_WeatherState;
    };

    // The time of day manager. The weather is dry up to 1 and rains harder and harder from there to 2.
    TimeOfDayManager* (*GetTimeOfDayManager)() = nullptr;

    struct RenderStageEnvMap
    {
        uint8_t pad[0x44];
        float mInteriorBlend;
    };

    // 0 in the interiors of the game, up to 1 outside
    GameRef<RenderStageEnvMap*> msStageEnvMap;

    struct RenderStageShadow
    {
        uint8_t pad[0x4B0];
        Matrix44 mHeightmapWorldView;
        Matrix44 mHeightmapProjection;
    };

    GameRef<RenderStageShadow*> msStageShadow;

    // a cutscene is playing
    GameRef<bool> msIsNisPlaying;
    // how long the last step of the world was, 0 while the game is paused
    GameRef<float> gSimDelta;

    void(*AddRenderCommand)(void* submitContext, int16_t type, int16_t state, void* data) = nullptr;
}

namespace Render
{
    struct RainManager
    {
        uint8_t pad[0x398];
        bool mRainEnabled;
    };

    GameRef<RainManager> gRainManager;

    // The name of an effect, cut off after 35 letters
    struct FXSettings
    {
        uint8_t pad[0x34];
        char mDebugName[36];
    };

    struct TransformNodeComponent
    {
        uint8_t pad[0x80];
        Matrix44 mWorldTransform;
    };

    // One effect that plays, linked to the next one. The links point at the links of the other effects.
    struct FXInstance
    {
        struct Links
        {
            Links* mPrev;
            Links* mNext;
        };

        uint8_t pad[0x30];
        Links mUpdateList;
        uint8_t pad40[0x10];
        FXSettings* mSettings;
        uint32_t mSettingsUID;
        uint8_t pad5C[0x78 - 0x5C];
        uint32_t mId;
        uint8_t pad7C[0x8D - 0x7C];
        bool mBasisRelativeToParent;
        uint8_t pad8E[0xF8 - 0x8E];
        TransformNodeComponent* mParentNode;
        Matrix44 mBasis;
    };
    static_assert(offsetof(FXInstance, mBasis) == 0x100);

    struct FXManager
    {
        uint8_t pad[0x48];
        FXInstance::Links mEffectsList;
        uint8_t pad58[0x70 - 0x58];
        bool mRenderRainWhileInside;
    };
    static_assert(offsetof(FXManager, mRenderRainWhileInside) == 0x70);

    GameRef<FXManager> gFXManager;

    GameRef<IDXGISwapChain*> sDXGISwapChain;
}

// What splashes onto the lens in a frame
struct Splashes
{
    // water that keeps coming: the spray of a boat or of a hydrant
    float spray = 0.0f;
    // one splash of water and one of blood
    float water = 0.0f;
    float blood = 0.0f;
};

namespace Effects
{
    // The effects of the game that wet the lens, by the start of their name; the first match counts. A splash hits once
    // when the effect starts, a spray as long as it plays, both less with the distance to the camera.
    struct Effect
    {
        std::string_view name;
        float radius;
        float splash;
        float spray;
        bool blood;
    };

    constexpr Effect effects[] =
    {
        { "CharacterSplash_Small",       4.0f, 0.3f, 0.0f, false },
        { "CharacterSplash_Large",       8.0f, 2.0f, 0.0f, false },
        { "HK_SwimSplashBig",            6.0f, 1.0f, 0.0f, false },
        { "HK_SwimSplash",               4.0f, 0.0f, 0.2f, false },
        { "HK_WaterSplash",              6.0f, 1.0f, 0.0f, false },
        { "HK_PuddleSplash",             5.0f, 0.5f, 0.0f, false },
        { "HK_DLC_BodySplash",           8.0f, 2.0f, 0.0f, false },
        { "HK_NIS_BodySplash",           8.0f, 2.0f, 0.0f, false },
        { "HK_ELEC_ScaffoldDrop1_Big",   8.0f, 2.0f, 0.0f, false },
        { "NIS_BSL_BigSplash",          10.0f, 2.0f, 0.0f, false },
        { "VehicleSplash",              10.0f, 2.0f, 0.0f, false },
        { "HK_BoatEnterWater",          12.0f, 2.0f, 0.0f, false },
        { "HK_BoatExitWater",           12.0f, 1.0f, 0.0f, false },
        { "NIS_BoatExitWater",          12.0f, 1.0f, 0.0f, false },
        { "NIS_BoatSplash",             12.0f, 2.0f, 0.0f, false },
        { "HK_GrenadeExplosion_Water",  12.0f, 3.0f, 0.0f, false },
        { "HK_BowSpray",                12.0f, 0.0f, 0.3f, false },
        { "HK_HullSpray_LowLOD",        12.0f, 0.0f, 0.0f, false },
        { "HK_HullSpray",               12.0f, 0.0f, 0.3f, false },
        { "HK_PlayerSpray",             12.0f, 0.0f, 0.3f, false },
        { "HK_BoatPropSpray_Idle",      12.0f, 0.0f, 0.0f, false },
        { "HK_BoatPropSpray",           12.0f, 0.0f, 0.3f, false },
        { "NIS_HullSpray",              12.0f, 0.0f, 0.3f, false },
        { "NIS_PropSpray",              12.0f, 0.0f, 0.3f, false },
        { "HK_Hydrant",                  8.0f, 0.0f, 1.0f, false },
        { "Hydrant_Spray",               8.0f, 0.0f, 1.0f, false },
        { "HK_FireHose_Impact",          5.0f, 0.0f, 1.0f, false },
        { "HK_FireSprinkler_Effect",     4.0f, 0.0f, 0.5f, false },
        { "HK_WaterSpray",               4.0f, 0.0f, 0.5f, false },
        { "HK_M1_WaveSplash",            6.0f, 1.0f, 0.0f, false },
        { "WaveSplash",                  6.0f, 0.0f, 0.5f, false },
        { "HK_CombatBlood",              3.0f, 1.0f, 0.0f, true },
        { "CombatBlood",                 3.0f, 1.0f, 0.0f, true },
        { "HK_Melee_Blood",              4.0f, 2.0f, 0.0f, true },
        { "HK_FinalKillBlood",           4.0f, 3.0f, 0.0f, true },
        { "HK_HeadBlood",                4.0f, 2.0f, 0.0f, true },
        { "HK_HeadsmashBlood",           4.0f, 2.0f, 0.0f, true },
        { "HK_Headsmash_VentBlood",      4.0f, 2.0f, 0.0f, true },
        { "HK_TrailingBlood",            4.0f, 1.0f, 0.0f, true },
        { "HK_Blood_ArterialSpray",      4.0f, 3.0f, 0.0f, true },
        { "HK_NB_NIS_BloodSquibb",       4.0f, 3.0f, 0.0f, true },
        { "B4resize_Fridge_Head",        4.0f, 3.0f, 0.0f, true },
        { "Fridge_HeadStrike_Blood",     4.0f, 3.0f, 0.0f, true },
        { "HK_ELEC_TableSaw_Hea",        4.0f, 3.0f, 0.0f, true },
        { "RoofTopFan_HeadStrike",       4.0f, 3.0f, 0.0f, true },
        { "Impact_Flesh",                4.0f, 2.0f, 0.0f, true },
        { "Impact_NIS_9MM_Flesh",        4.0f, 2.0f, 0.0f, true },
        { "Impact_Blade_Flesh",          4.0f, 2.0f, 0.0f, true },
        { "Impact_Vehicle_Flesh",        4.0f, 2.0f, 0.0f, true },
        { "Impact_HeadStrike_SlowMo",    4.0f, 2.0f, 0.0f, true },
    };

    const Effect* Find(std::string_view name)
    {
        for (const auto& effect : effects)
        {
            if (name.starts_with(effect.name))
                return &effect;
        }
        return nullptr;
    }

    // What hits the camera in this frame. Several at once don't add up, the strongest one counts.
    Splashes Collect(const RwV3d& camera)
    {
        // the names are looked at once
        static std::unordered_map<uint32_t, const Effect*> known;
        // the splashes that have hit already
        static uint32_t splashed[32]{};
        static size_t splashedCount = 0;

        Splashes result;
        auto& manager = Render::gFXManager.get();
        for (auto links = manager.mEffectsList.mNext; links != &manager.mEffectsList; links = links->mNext)
        {
            auto instance = reinterpret_cast<Render::FXInstance*>(reinterpret_cast<uint8_t*>(links) - offsetof(Render::FXInstance, mUpdateList));
            // an effect whose data is not loaded shows nothing
            if (!instance->mSettings)
                continue;

            auto [entry, added] = known.try_emplace(instance->mSettingsUID, nullptr);
            if (added)
                entry->second = Find({ instance->mSettings->mDebugName, strnlen(instance->mSettings->mDebugName, sizeof(instance->mSettings->mDebugName)) });
            const auto effect = entry->second;
            if (!effect)
                continue;

            const auto& place = instance->mParentNode && !instance->mBasisRelativeToParent ? instance->mParentNode->mWorldTransform : instance->mBasis;
            const RwV3d offset = { place.m[3][0] - camera.x, place.m[3][1] - camera.y, place.m[3][2] - camera.z };
            const float share = 1.0f - RwV3dLength(&offset) / effect->radius;
            if (share <= 0.0f)
                continue;

            result.spray = (std::max)(result.spray, effect->spray * share);
            if (effect->splash > 0.0f && std::ranges::find(splashed, instance->mId) == std::end(splashed))
            {
                splashed[splashedCount++ % std::size(splashed)] = instance->mId;
                auto& amount = effect->blood ? result.blood : result.water;
                amount = (std::max)(amount, effect->splash * share);
            }
        }
        return result;
    }
}

// What the drops of a frame are drawn with, gathered while the game records the frame
struct FrameState
{
    // what the command of the game holds: the data of the callback and the callback
    FrameState* self;
    void(*callback)(FrameState*);

    RwV3d right, up, at, pos;
    float intensity;
    Splashes splashes;
    float timeStep;
    bool clear;
    Illusion::Target* heightmap;
    Matrix44 heightmapMatrix;
};

// The depth map the game keeps of the world around the camera, seen from above. It is copied every few frames while it
// rains and read once the copy is done, so nothing waits for it.
namespace RainCover
{
    using Microsoft::WRL::ComPtr;

    ComPtr<ID3D11Texture2D> copy;
    D3D11_TEXTURE2D_DESC copyDesc{};
    bool pending = false;
    // where the camera was in the map when it was copied, and the depth of what is just over it
    float mapX = 0.0f, mapY = 0.0f, lensDepth = 0.0f;
    // how much of the last while the lens was covered
    float cover = 0.0f;
    bool covered = false;

    // The rain is stopped by what is at least this high over the camera
    constexpr float LensHeight = 0.5f;
    constexpr float CoverSeconds = 0.15f;

    void Reset()
    {
        copy.Reset();
        copyDesc = {};
        pending = false;
        cover = 0.0f;
        covered = false;
    }

    void Update(const FrameState& frame)
    {
        ComPtr<ID3D11DeviceContext> context;
        ComPtr<ID3D11Device> device;
        auto resource = frame.heightmap->mDepthTexture->mTexturePlat->mResource;
        resource->GetDevice(&device);
        device->GetImmediateContext(&context);

        if (pending)
        {
            D3D11_MAPPED_SUBRESOURCE map{};
            if (SUCCEEDED(context->Map(copy.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map)))
            {
                pending = false;
                // the map lies in front of the camera, which stands right at its edge
                const int32_t x = std::clamp(int32_t(mapX * copyDesc.Width), 0, int32_t(copyDesc.Width) - 1);
                const int32_t y = std::clamp(int32_t(mapY * copyDesc.Height), 0, int32_t(copyDesc.Height) - 1);
                // 24 bits of depth, farther away further down
                const uint32_t texel = reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(map.pData) + y * map.RowPitch)[x];
                covered = (texel & 0xFFFFFF) / 16777215.0f < lensDepth;
                context->Unmap(copy.Get(), 0);
            }
        }

        if (!pending)
        {
            ComPtr<ID3D11Texture2D> texture;
            resource->QueryInterface(IID_PPV_ARGS(&texture));
            D3D11_TEXTURE2D_DESC desc{};
            texture->GetDesc(&desc);
            if (!copy || desc.Width != copyDesc.Width)
            {
                copy.Reset();
                desc.Usage = D3D11_USAGE_STAGING;
                desc.BindFlags = 0;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                desc.MiscFlags = 0;
                if (FAILED(device->CreateTexture2D(&desc, nullptr, &copy)))
                    return;
                copyDesc = desc;
            }
            context->CopyResource(copy.Get(), resource);
            const RwV3d over = { frame.pos.x, frame.pos.y, frame.pos.z + LensHeight };
            const auto project = [&](int column)
            {
                const auto& m = frame.heightmapMatrix.m;
                return over.x * m[0][column] + over.y * m[1][column] + over.z * m[2][column] + m[3][column];
            };
            mapX = project(0) * 0.5f + 0.5f;
            mapY = project(1) * -0.5f + 0.5f;
            lensDepth = project(2);
            pending = true;
        }

        cover += ((covered ? 1.0f : 0.0f) - cover) * (1.0f - expf(-WaterDrops::FrameSeconds() / CoverSeconds));
    }
}

// on the thread that draws, with the picture of the world bound as the render target
static void DrawDrops(FrameState* frame)
{
    Xrd::Init(Xrd::RENDERER_D3D11, Render::sDXGISwapChain.get());

    // a cutscene starts with a clean lens, and so does every shot it cuts to
    if (frame->clear)
        WaterDrops::Clear();

    // the drops run on the time of the world and stand still while it is paused
    static float timeStep = 0.0f;
    timeStep = frame->timeStep;
    WaterDrops::fTimeStep = &timeStep;
    WaterDrops::isPaused = timeStep == 0.0f;

    if (frame->intensity > 0.0f)
        RainCover::Update(*frame);

    WaterDrops::right = frame->right;
    WaterDrops::up = frame->up;
    WaterDrops::at = frame->at;
    WaterDrops::pos = frame->pos;
    WaterDrops::ms_rainIntensity = RainCover::cover > 0.5f ? 0.0f : frame->intensity;

    WaterDrops::Process();
    if (frame->splashes.spray > 0.0f)
        WaterDrops::FillScreenMovingRate(frame->splashes.spray);
    if (frame->splashes.water > 0.0f)
        WaterDrops::FillScreenMoving(frame->splashes.water);
    if (frame->splashes.blood > 0.0f && WaterDrops::bBloodDrops)
        WaterDrops::FillScreenMoving(frame->splashes.blood, true);
    WaterDrops::Render();
}

static float RainIntensity()
{
    if (!Render::gRainManager.get().mRainEnabled)
        return 0.0f;
    const float rain = std::clamp(UFG::GetTimeOfDayManager()->m_WeatherState - 1.0f, 0.0f, 1.0f);
    if (Render::gFXManager.get().mRenderRainWhileInside)
        return rain;
    // the rain of the game fades out with the interior
    return rain * (std::min)(UFG::msStageEnvMap.get()->mInteriorBlend * 2.0f, 1.0f);
}

// on the thread that records the frame, between the world and the HUD
static void RecordDrops(UFG::RenderContext* context, void* submitContext)
{
    // The columns of the view are the right, the up and the back of the camera, in a world whose up is z. The effect
    // takes right as pointing to the left of the screen.
    const auto& view = context->mMainWorldView.m;
    const auto axis = [&](int column) { return RwV3d{ view[0][column], view[1][column], view[2][column] }; };
    const auto position = [&](int row) { return -(view[3][0] * view[row][0] + view[3][1] * view[row][1] + view[3][2] * view[row][2]); };
    const RwV3d right = axis(0), up = axis(1), back = axis(2);
    const RwV3d pos = { position(0), position(1), position(2) };

    // Off, or neither water nor a drop: the frame of the game stays as it is
    const float timeStep = UFG::gSimDelta.get();
    float intensity = 0.0f;
    Splashes splashes;
    if (WaterDrops::bEnabled && context->mRenderWorld)
    {
        intensity = RainIntensity();
        if (timeStep > 0.0f)
            splashes = Effects::Collect(pos);
    }
    const bool wet = intensity > 0.0f || splashes.spray > 0.0f || splashes.water > 0.0f || splashes.blood > 0.0f;
    if (!wet && WaterDrops::ms_numDrops <= 0 && !WaterDrops::bForceRain && !WaterDrops::ms_settingsChanged)
        return;

    // the thread that draws is never this many frames behind
    static FrameState frames[16];
    static uint32_t count = 0;
    auto& frame = frames[count++ % std::size(frames)];
    frame.self = &frame;
    frame.callback = DrawDrops;
    frame.right = { -right.x, -right.y, -right.z };
    frame.up = up;
    frame.at = { -back.x, -back.y, -back.z };
    frame.pos = pos;
    frame.intensity = intensity;
    frame.splashes = splashes;
    frame.timeStep = timeStep;

    // a cutscene that starts, or a cut to another shot of it: the camera does not travel or turn that far in a frame
    static RwV3d lastPos{}, lastAt{};
    static bool wasCutscene = false;
    const bool cutscene = UFG::msIsNisPlaying.get();
    RwV3d travel;
    RwV3dSub(&travel, &frame.pos, &lastPos);
    const bool cut = RwV3dLength(&travel) > 2.0f || RwV3dDotProduct(&frame.at, &lastAt) < 0.8f;
    frame.clear = !context->mRenderWorld || (cutscene && (!wasCutscene || cut));
    lastPos = frame.pos;
    lastAt = frame.at;
    wasCutscene = cutscene;

    frame.heightmap = context->mHeightmapTarget;
    const auto shadow = UFG::msStageShadow.get();
    frame.heightmapMatrix = shadow->mHeightmapWorldView * shadow->mHeightmapProjection;

    UFG::AddRenderCommand(submitContext, Illusion::CommandCallback, 0, &frame);
}

void Init()
{
    WaterDrops::ReadSettings();
    WaterDrops::ms_rainIntensity = 0.0f;

    // Render::RainManager::Update
    auto pattern = hook::pattern("48 89 5C 24 08 57 48 81 EC A0 00 00 00 48 8B 05 ? ? ? ? F3 0F 10 15");
    UFG::msStageEnvMap.SetAddress(injector::ReadRelativeOffset(pattern.get_first(16)).as_int());
    UFG::GetTimeOfDayManager = (decltype(UFG::GetTimeOfDayManager))injector::GetBranchDestination(pattern.get_first(0x4A)).as_int();

    pattern = hook::pattern("4C 8B 83 A0 03 00 00 8B 15 ? ? ? ? 48 8D 0D");
    Render::gFXManager.SetAddress(injector::ReadRelativeOffset(pattern.get_first(16)).as_int());

    // CompositeLightsAndEffects: the time step and the rain of the frame
    pattern = hook::pattern("F3 0F 10 1D ? ? ? ? 4C 8D 45 20 48 8B D7 48 8D 0D");
    UFG::gSimDelta.SetAddress(injector::ReadRelativeOffset(pattern.get_first(4)).as_int());
    Render::gRainManager.SetAddress(injector::ReadRelativeOffset(pattern.get_first(18)).as_int());

    pattern = hook::pattern("80 3D ? ? ? ? 00 75 0F 80 3D ? ? ? ? 00 41 B8 5D D4 37 DA");
    UFG::msIsNisPlaying.SetAddress(injector::ReadRelativeOffset(pattern.get_first(11)).as_int() + 1);

    // SetRainState: the depth map the rain of the game is stopped by
    pattern = hook::pattern("48 8B 0D ? ? ? ? 48 81 C1 B0 04 00 00 4C 8D 41 40");
    UFG::msStageShadow.SetAddress(injector::ReadRelativeOffset(pattern.get_first(3)).as_int());

    // LayerSubmitContext::AddRenderCommand
    pattern = hook::pattern("48 8B 89 78 0C 00 00 E9");
    UFG::AddRenderCommand = pattern.get_first<void(void*, int16_t, int16_t, void*)>();

    // CompositeFinalAndDrawUI: the world is in the back buffer, the HUD and the menus follow
    pattern = hook::pattern("48 8B 0D ? ? ? ? 48 85 C9 0F 84 ? ? ? ? 0F B6 87 62 03 00 00 88 81 C0 00 00 00");
    static auto CompositeHook = safetyhook::create_mid(pattern.get_first(), [](SafetyHookContext& ctx)
    {
        RecordDrops(reinterpret_cast<UFG::RenderContext*>(ctx.rdi), reinterpret_cast<void*>(ctx.rbp + 0x1D0));
    });

    // Render::ReleaseSwapChain: another window mode, a lost device or the end of the game
    pattern = hook::pattern("48 83 EC 28 48 8B 0D ? ? ? ? 48 85 C9 74 12 48 8B 01 45 33 C0 33 D2 FF 50 50");
    Render::sDXGISwapChain.SetAddress(injector::ReadRelativeOffset(pattern.get_first(7)).as_int());
    static auto ReleaseSwapChainHook = safetyhook::create_mid(pattern.get_first(), [](SafetyHookContext& ctx)
    {
        RainCover::Reset();
        WaterDrops::Shutdown();
        Xrd::Shutdown();
    });
}

extern "C" __declspec(dllexport) void InitializeASI()
{
    std::call_once(CallbackHandler::flag, []()
    {
        RegisterOldPluginCheck();
        CallbackHandler::RegisterCallbackAtGetSystemTimeAsFileTime(Init, hook::pattern("48 89 5C 24 08 57 48 81 EC A0 00 00 00 48 8B 05 ? ? ? ? F3 0F 10 15"));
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
