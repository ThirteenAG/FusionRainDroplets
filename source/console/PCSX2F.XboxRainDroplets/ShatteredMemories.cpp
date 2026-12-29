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
    uint8_t object[12];
    uintptr_t area;
    uint8_t unused0[100];
    int active, visible;
    uint8_t unused1[36];
    float density, targetDensity, fade;
    uint8_t unused2[32];
    // Under a roof only the flakes in front of this plane are drawn.
    int sheltered;
    float plane[4];
    uint8_t unused3[76];
    uintptr_t next;
};
static_assert(offsetof(Snow, active) == 116 && offsetof(Snow, density) == 160 && offsetof(Snow, sheltered) == 204 &&
    offsetof(Snow, plane) == 208 && offsetof(Snow, next) == 300);

constexpr uintptr_t MemoryBegin = 0x00100000, MemoryEnd = 0x02000000;
constexpr unsigned SceneCamera = 0xC, ScenePlayer = 0x14;
uintptr_t scene, snowList;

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
    if (!Valid<uint8_t[612]>(player))
        return 0.0f;
    const uintptr_t area = at<uintptr_t>(player + 12), link = at<uintptr_t>(player + 608);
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

// The engine collects its drawing commands and an interrupt sends them on later, one
// block after the other. A block of this kind is a function, called once everything
// before it is drawn. That is when the drops belong into the picture; the game goes on
// with its next frame meanwhile. It runs inside the interrupt: no floating point here.
constexpr int CallFunction = 0x4F;
pcsx2::GameFunction<void(uintptr_t, int)> addCommands;
int WorldDrawn(int)
{
    PCSX2F_GuestBeforeUIDraw();
    return 1;
}

// Between the world and everything drawn over it.
pcsx2::GameCallback<int()> overlaysEntry;
injector::hook_back<int()> resetStates;
int BeforeOverlays()
{
    if (Ready())
    {
        auto& packet = Data();
        const uintptr_t camera = at<uintptr_t>(scene + SceneCamera);
        const uintptr_t frame = Valid<uint8_t[8]>(camera) ? at<uintptr_t>(camera + 4) : 0;
        packet.enabled = Valid<uint8_t[16 + sizeof(Matrix)]>(frame);
        packet.rain = 0.0f;
        packet.snow = 0.0f;
        if (packet.enabled)
        {
            Camera(packet, at<Matrix>(frame + 16));
            packet.snow = SnowAt(packet.position);
            addCommands(reinterpret_cast<uintptr_t>(&WorldDrawn), CallFunction);
        }
    }
    return resetStates.fun();
}
}

bool ShatteredMemories()
{
    const uintptr_t overlays = pattern.get(0, "90 02 42 AE ? ? 02 3C ? ? 03 8E", -4);
    const uintptr_t player = pattern.get(0, "04 00 40 10 2D 20 00 00 60 02 42 8C", -8);
    const uintptr_t list = pattern.get(0, "14 00 00 52 30 00 B0 7B 0C 00 02 8E 00 00 00 00", -8);
    const uintptr_t add = pattern.get(0, "D0 FF BD 27 ? ? 02 3C ? ? 42 8C ? ? 03 3C", 0);
    if (!overlays || !player || !list || !add)
        return false;
    addCommands.bind(add);
    scene = GetAbsoluteAddress(player) - ScenePlayer;
    snowList = GetAbsoluteAddress(list);
    if (injector::InitializeCheckedRuntime() != PCSX2_HOOK_OK)
        return false;
    overlaysEntry.bind(BeforeOverlays);
    resetStates.fun = injector::MakeCALL(overlays, overlaysEntry.address()).get();
    return injector::FlushCaches() == PCSX2_HOOK_OK;
}
}
