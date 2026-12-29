#include "Game.hpp"
namespace rain
{
namespace
{
// The game keeps one list of snow volumes. Each belongs to an area and holds
// its own density and fade; the camera director draws those of the player's
// area and of the area linked to it.
struct Snow
{
    uint8_t object[8];
    uintptr_t area;
    uint8_t unused0[104];
    uint8_t active, visible, unused1[22];
    float density, targetDensity, fade;
    uint8_t unused2[32];
    // Under a roof only the flakes in front of this plane are drawn.
    uint8_t sheltered, unused3[3];
    float plane[4];
    uint8_t unused4[72];
    uintptr_t next;
};
static_assert(offsetof(Snow, active) == 116 && offsetof(Snow, density) == 140 && offsetof(Snow, sheltered) == 184 &&
    offsetof(Snow, plane) == 188 && offsetof(Snow, next) == 276);

uintptr_t scene, snowList, listPosition, runState;
constexpr int Paused = 2;
constexpr unsigned SceneCamera = 0xC, ScenePlayer = 0x14;

template <class T>
T& at(uintptr_t address)
{
    return *reinterpret_cast<T*>(address);
}
template <class T>
bool Valid(uintptr_t address)
{
    return !(address & 3) && Readable(address, sizeof(T), MemoryBegin, MemoryEnd);
}

float SnowAt(const Vec3& position)
{
    const uintptr_t player = at<uintptr_t>(scene + ScenePlayer);
    if (!Valid<uint8_t[596]>(player))
        return 0.0f;
    const uintptr_t area = at<uintptr_t>(player + 8), link = at<uintptr_t>(player + 592);
    const uintptr_t linked = Valid<uint8_t[8]>(link) ? at<uintptr_t>(link + 4) : 0;
    float result = 0.0f;
    unsigned guard = 0;
    for (uintptr_t next = at<uintptr_t>(snowList); Valid<Snow>(next) && ++guard < 64; next = at<Snow>(next).next)
    {
        const auto& snow = at<Snow>(next);
        if (!snow.active || !snow.visible || (snow.area != area && snow.area != linked))
            continue;
        if (snow.sheltered &&
            snow.plane[0] * position.x + snow.plane[1] * position.y + snow.plane[2] * position.z + snow.plane[3] <= 0.0f)
            continue;
        const float amount = snow.density * snow.fade;
        if (amount > result)
            result = amount < 1.0f ? amount : 1.0f;
    }
    return result;
}

// The camera is reset for the overlays, so it is read before the scene is drawn.
SafetyMipsMid drawScene;
void ReadCamera(SafetyMipsContext&)
{
    auto& packet = Data();
    const uintptr_t camera = at<uintptr_t>(scene + SceneCamera);
    const uintptr_t frame = Valid<uint8_t[8]>(camera) ? at<uintptr_t>(camera + 4) : 0;
    // The drops are drawn over the menus too, so they go away while the game is paused.
    packet.enabled = Valid<uint8_t[16 + sizeof(Matrix)]>(frame) && at<int>(runState) != Paused;
    packet.rain = 0.0f;
    packet.snow = 0.0f;
    if (!packet.enabled)
        return;
    Camera(packet, at<Matrix>(frame + 16));
    packet.snow = SnowAt(packet.position);
}

// Between the world and everything drawn over it.
injector::hook_back<int(int)> resetStates;
int BeforeOverlays(int argument)
{
    Report(at<uint32_t>(listPosition));
    return resetStates.fun(argument);
}
}

bool ShatteredMemories()
{
    const uintptr_t draw = pattern.get(0, "40 FF BD 27 00 00 A6 8C ? ? 07 3C AC 00 B2 AF ? ? E7 8C ? ? 12 3C A8 00 B1 AF", 0);
    const uintptr_t overlays = pattern.get(0, "01 00 04 34 ? ? ? ? 88 02 24 A2", 4);
    const uintptr_t list = pattern.get(0, "? ? 04 3C ? ? 92 8C 05 00 40 16", 0);
    const uintptr_t gu = pattern.get(0, "25 70 CF 01 00 00 A3 8F ? ? 0F 3C 08 00 AC 8F ? ? EF 25 44 00 F8 8D", 8);
    const uintptr_t paused = pattern.get(0, "? ? 04 3C ? ? 84 8C 02 00 82 38 08 00 E0 03 01 00 42 2C", 0);
    if (!draw || !overlays || !list || !gu || !paused)
        return false;
    scene = GetAbsoluteAddress(draw, 0x14, 0x20);
    snowList = GetAbsoluteAddress(list);
    runState = GetAbsoluteAddress(paused);
    listPosition = GetAbsoluteAddress(gu, 0, 8) + 0x44;
    if (!console::portable::Begin())
        return false;
    safetymips::Options options;
    options.preserve = PSP_HOOK_SAVE_FPU;
    drawScene = safetymips::create_mid<&ReadCamera>(draw, nullptr, options);
    resetStates.fun = injector::MakeCALL(overlays, BeforeOverlays).get();
    return console::portable::Finish() == 0;
}
}
