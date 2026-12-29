#define XRD_ENABLE_D3D9
#define XRD_NO_D3DX
#include "xrd/xrd.h"
#include <safetyhook.hpp>
#include <mutex>
#include <atomic>

namespace
{
    uintptr_t* active;
    uintptr_t* renderer;
    float rain;
    uintptr_t* physics;
    uintptr_t castRay;
    const DWORD* physicsSlot;
    std::mutex cameraLock;
    RwV3d pendingPosition{};
    bool pendingQuery = false;
    std::atomic<bool> coveredByRoof{ true };

    bool UnderCover(const RwV3d& position)
    {
        const auto world = *physics;
        if (!world || !*reinterpret_cast<uintptr_t*>(world + 0x23C))
            return true;

        // A null collector requests the closest hit.
        RwV3d destination = position;
        destination.y += 100.0f;
        uint32_t filter = 0;
        uint8_t hit[96]{};
        bool covered;
        __asm
        {
            xor edi, edi
            push edi
            lea edx, filter
            push edx
            lea edx, hit
            push edx
            push world
            mov ecx, position
            lea eax, destination
            call castRay
            mov covered, al
        }
        return covered;
    }

    void UpdateCover(SafetyHookContext&)
    {
        RwV3d position;
        {
            std::scoped_lock lock(cameraLock);
            if (!pendingQuery)
                return;
            position = pendingPosition;
            pendingQuery = false;
        }
        // Only the simulation thread has a Havok monitor during play.
        coveredByRoof = !TlsGetValue(*physicsSlot) || UnderCover(position);
    }

    RwV3d WorldAxis(const RwV3d& v)
    {
        return { v.x, v.z, v.y };
    }

    void Render(SafetyHookContext& regs)
    {
        if (*reinterpret_cast<const int*>(regs.esp + 8) != 1 || !*active || !*renderer)
            return;
        auto device = *reinterpret_cast<IDirect3DDevice9**>(*active + 0x5BC);
        const auto viewport = *renderer + 3712 + 16;
        const auto camera = *reinterpret_cast<const uintptr_t*>(viewport + 40);
        if (!device || !camera)
            return;

        // Invert the rendered view so the roof test follows the active camera.
        const auto view = reinterpret_cast<const float*>(viewport + 0xAA0);
        const RwV3d right{ view[0], view[4], view[8] };
        const RwV3d up{ view[1], view[5], view[9] };
        const RwV3d forward{ view[2], view[6], view[10] };
        const RwV3d position{
            -view[12] * right.x - view[13] * up.x - view[14] * forward.x,
            -view[12] * right.y - view[13] * up.y - view[14] * forward.y,
            -view[12] * right.z - view[13] * up.z - view[14] * forward.z
        };
        WaterDrops::right = WorldAxis(right);
        WaterDrops::up = WorldAxis(up);
        WaterDrops::at = WorldAxis(forward);
        WaterDrops::pos = WorldAxis(position);
        WaterDrops::ms_rainIntensity = std::exchange(rain, 0.0f);
        Xrd::Init(XRD_DEVICE_RENDERER, device);
        if (WaterDrops::ms_rainIntensity > 0.0f || WaterDrops::bForceRain || WaterDrops::ms_numDrops)
        {
            std::scoped_lock lock(cameraLock);
            pendingPosition = position;
            pendingQuery = true;
        }
        if (coveredByRoof.load())
        {
            WaterDrops::Clear();
            return;
        }
        WaterDrops::Process();
        WaterDrops::Render();
    }

    void Init()
    {
        WaterDrops::ReadSettings();
        auto ray = hook::pattern("8B 15 ? ? ? ? 8D 44 24 14 50 83 C1 EC 51 8B 4C 24 58 8D 84 0C D4 00 00 00 8D 8C 0C 4C 01 00 00 52 8B FE C6 84 24 74 05 00 00 00 E8").get_first<uint8_t>();
        physics = *reinterpret_cast<uintptr_t**>(ray + 2);
        castRay = reinterpret_cast<uintptr_t>(ray + 49) + *reinterpret_cast<int32_t*>(ray + 45);
        physicsSlot = *hook::pattern("55 8B EC 83 E4 F0 83 EC 24 53 56 8B F0 A1 ? ? ? ? 57 50 FF 15 ? ? ? ? 8B C8 8B 79 04 3B 79 0C 73 19").get_first<const DWORD*>(14);
        static auto update = safetyhook::create_mid(hook::pattern("8D 80 ? ? ? ? 8D 98 E0 0F 00 00 8D B8 E0 11 00 00 B9 20 00 00 00").get_first(), UpdateCover);
        active = *hook::pattern("A1 ? ? ? ? C7 05 ? ? ? ? 01 00 00 00 88 1D ? ? ? ? A3 ? ? ? ? E8").get_first<uintptr_t*>(1);
        renderer = *hook::pattern("A1 ? ? ? ? 0F B7 B8 90 2B 00 00 32 C9 0F 28").get_first<uintptr_t*>(1);
        static auto weather = safetyhook::create_mid(hook::pattern("F3 0F 10 9B 48 02 00 00 0F 2F C3 56 57 F3 0F 11 5C 24 0C").get_first(), [](SafetyHookContext& regs)
        {
            rain = std::clamp(*reinterpret_cast<const float*>(regs.ebx + 0x248), 0.0f, 1.0f);
        });
        static auto reset = safetyhook::create_mid(hook::pattern("A3 ? ? ? ? E8 ? ? ? ? A1 ? ? ? ? 3B 05 ? ? ? ? 0F 85 ? ? ? ? 89 1D").get_first(), [](SafetyHookContext&)
        {
            WaterDrops::Reset();
        });
        static auto hud = safetyhook::create_mid(hook::pattern("55 8B EC 83 E4 F0 81 EC 74 01 00 00 53 56 8B 75 08 33 D2 39 56 0C").get_first(), Render);
    }
}

extern "C" __declspec(dllexport) void InitializeASI()
{
    std::call_once(CallbackHandler::flag, []()
    {
        RegisterOldPluginCheck();
        CallbackHandler::RegisterCallback(Init, hook::pattern("F3 0F 11 86 C8 2B 00 00 F3 0F 11 86 CC 2B 00 00"));
    });
}

BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH && !IsUALPresent())
        InitializeASI();
    return TRUE;
}
