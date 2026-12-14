// Direct3D 9, the API this game uses
#define XRD_ENABLE_D3D9
#include "xrd/xrd.h"

void RegisterFountains()
{
    WaterDrops::RegisterGlobalEmitter({ 1448.16699f, 1737.32788f, 14.3802023f });
    WaterDrops::RegisterGlobalEmitter({ 1458.16797f, 1724.57727f, 14.0609770f });
    WaterDrops::RegisterGlobalEmitter({ 1459.05823f, 1741.43860f, 14.3181515f });
    WaterDrops::RegisterGlobalEmitter({ 1444.47217f, 1743.65039f, 14.3181515f });
    WaterDrops::RegisterGlobalEmitter({ 1442.56702f, 1730.56396f, 14.3181429f });
}

void Init()
{
    WaterDrops::ReadSettings();

    RegisterFountains();

    WaterDrops::ms_rainIntensity = 0.0f;

    static auto ppDevice = *hook::get_pattern<uint32_t>("B8 ? ? ? ? 89 9F", 1);
    static auto pCamMatrix = *hook::get_pattern<uint32_t>("BF ? ? ? ? F3 A5 89 1D ? ? ? ? 8B 4D B8", 1);
    static uint32_t* bRainCheck = nullptr;

    auto pattern = hook::pattern("A1 ? ? ? ? 8B 10 50");
    static auto dword_8AFA60 = *pattern.get_first<uint32_t*>(1);
    struct EndSceneHook
    {
        void operator()(injector::reg_pack& regs)
        {
            regs.eax = *(uint32_t*)(dword_8AFA60);
            //WaterDrops::ms_rainIntensity = 0.0f;            
        }
    }; injector::MakeInline<EndSceneHook>(pattern.get_first(0));

    // Every IDirect3DDevice9::Reset of the game: the lost-device reset, the display mode change and the back
    // buffer resize. The drops' D3DPOOL_DEFAULT resources must be gone before each, or Reset fails. Each site
    // loads the device with mov eax, [ebx+158h] right before the call; the patterns of the last two end on that
    // load, since Fusion Fix hooks the code right after it.
    struct ResetHook
    {
        void operator()(injector::reg_pack& regs)
        {
            regs.eax = *(uint32_t*)(regs.ebx + 0x158);
            WaterDrops::Reset();
        }
    };
    pattern = hook::pattern("8B 83 ? ? ? ? 83 EC 38");
    injector::MakeInline<ResetHook>(pattern.get_first(0), pattern.get_first(6));

    pattern = hook::pattern("8D 43 14 50 8B C3 E8 ? ? ? ? 8B 83 ? ? ? ?");
    injector::MakeInline<ResetHook>(pattern.get_first(11), pattern.get_first(17));

    pattern = hook::pattern("89 4D 00 8D 54 24 ? 89 44 24 ? 8B 83 ? ? ? ?");
    injector::MakeInline<ResetHook>(pattern.get_first(11), pattern.get_first(17));

    pattern = hook::pattern("8D 95 ? ? ? ? 52 68 ? ? ? ? 56 E8 ? ? ? ? 83 C4 0C E9 ? ? ? ? 6A 0A");
    struct RainHook
    {
        void operator()(injector::reg_pack& regs)
        {
            regs.edx = regs.ebp + 0x158;
            bRainCheck = (uint32_t*)regs.edx;
        }
    }; injector::MakeInline<RainHook>(pattern.get_first(0), pattern.get_first(6));

    pattern = hook::pattern("C7 44 24 ? ? ? ? ? 7E 51");
    struct CamNoRainHook
    {
        void operator()(injector::reg_pack& regs)
        {
            *(uint32_t*)(regs.esp + 0x14) = 0;

            if (*(uint8_t*)(regs.eax + 0x2C) == 0)
            {
                auto ptr = *(uint8_t**)(regs.eax + 0x24);
                if (ptr)
                {
                    if (!*ptr)
                        WaterDrops::ms_rainIntensity = 0.0f;
                    else
                        WaterDrops::ms_rainIntensity = 1.0f;
                }
                else
                {
                    WaterDrops::ms_rainIntensity = 0.0f;
                }
            }
        }
    }; injector::MakeInline<CamNoRainHook>(pattern.get_first(0), pattern.get_first(8));

    static auto loc_5D1CAF = (uintptr_t)hook::get_pattern<uintptr_t>("83 EF 04 83 ED 01", 0);
    static auto dw8AFA60 = (uintptr_t*)dword_8AFA60;
    pattern = hook::pattern("C6 83 ? ? ? ? ? 83 EF 04 83 ED 01");
    struct Render
    {
        void operator()(injector::reg_pack& regs)
        {
            *(uint8_t*)(regs.ebx + 0x1D8) = 0;

            if (regs.ebp == 5)
            {
                (*(void(__stdcall**)(int, int, int))(*(int*)*(int*)dw8AFA60 + 260))(*(int*)dw8AFA60, 0, 0);
                (*(void(__stdcall**)(int, int, int))(*(int*)*(int*)dw8AFA60 + 260))(*(int*)dw8AFA60, 1, 0);
                (*(void(__stdcall**)(int, int, int))(*(int*)*(int*)dw8AFA60 + 260))(*(int*)dw8AFA60, 2, 0);
                (*(void(__stdcall**)(int, int, int))(*(int*)*(int*)dw8AFA60 + 260))(*(int*)dw8AFA60, 3, 0);

                auto pDevice = *(LPDIRECT3DDEVICE9*)(ppDevice + 0x158);

                auto right = *(RwV3d*)(pCamMatrix + 0x00);
                auto up = *(RwV3d*)(pCamMatrix + 0x10);
                auto at = *(RwV3d*)(pCamMatrix + 0x20);
                auto pos = *(RwV3d*)(pCamMatrix + 0x30);

                // The third row of the camera matrix points back out of the
                // picture, the way the game of the Parallel Lines plugin has it
                // too: forward is the other way.
                WaterDrops::right = { -right.x, -right.z, -right.y };
                WaterDrops::up = { up.x, up.z, up.y };
                WaterDrops::at = { -at.x, -at.z, -at.y };
                WaterDrops::pos = { pos.x, pos.z, pos.y };

                Xrd::Init(XRD_DEVICE_RENDERER, pDevice);
                WaterDrops::Process();

                WaterDrops::Render();
            }
        }
    }; injector::MakeInline<Render>(pattern.get_first(0), pattern.get_first(7));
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