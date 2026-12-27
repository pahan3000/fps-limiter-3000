// Optional AMD ADLX companion for FPS Limiter.
// Build this as a 64-bit Windows C++ console program with AMD's official ADLX SDK.
// Intentionally refuses multiple displays/GPUs: Playnite must not change the wrong device.
//
// Commands (stdout contract):
//   state            -> prints 0 or 1 (FreeSync enabled)           on success
//   on | off         -> prints OK                                   on success
//   vsync-state      -> prints 0..3 (AMD "Wait for Vertical Refresh" mode) on success
//   vsync-set <0-3>  -> prints OK                                   on success
//        0 = Always off, 1 = Off unless app specifies,
//        2 = On unless app specifies, 3 = Always on
// Failure returns nonzero; no fallback to undocumented registry/settings writes.
#include "SDK/ADLXHelper/Windows/Cpp/ADLXHelper.h"
#include "SDK/Include/IDisplays.h"
#include "SDK/Include/IDisplaySettings.h"
#include "SDK/Include/I3DSettings.h"
#include <iostream>
#include <string>
using namespace adlx;

static int RunFreeSync(ADLXHelper& helper, const std::string& command)
{
    int result = 3;
    ADLX_RESULT res;
    do
    {
        auto system = helper.GetSystemServices();
        if (system == nullptr) break;
        IADLXDisplayServicesPtr displayService;
        res = system->GetDisplaysServices(&displayService);
        if (ADLX_FAILED(res) || displayService == nullptr) break;
        IADLXDisplayListPtr displays;
        res = displayService->GetDisplays(&displays);
        if (ADLX_FAILED(res) || displays == nullptr) break;
        // Fail closed on multiple AMD displays until display-ID mapping is implemented.
        if ((displays->End() - displays->Begin()) != 1) { result = 4; break; }
        IADLXDisplayPtr display;
        res = displays->At(displays->Begin(), &display);
        if (ADLX_FAILED(res) || display == nullptr) break;
        IADLXDisplayFreeSyncPtr freeSync;
        res = displayService->GetFreeSync(display, &freeSync);
        if (ADLX_FAILED(res) || freeSync == nullptr) break;
        adlx_bool supported = false;
        res = freeSync->IsSupported(&supported);
        if (ADLX_FAILED(res) || !supported) { result = 5; break; }
        adlx_bool enabled = false;
        res = freeSync->IsEnabled(&enabled);
        if (ADLX_FAILED(res)) break;
        if (command == "state")
        {
            std::cout << (enabled ? "1" : "0") << std::endl;
            result = 0;
            break;
        }
        adlx_bool target = command == "on";
        if (enabled != target)
        {
            res = freeSync->SetEnabled(target);
            if (ADLX_FAILED(res)) break;
            // Driver accepted a request; confirm it actually took effect.
            res = freeSync->IsEnabled(&enabled);
            if (ADLX_FAILED(res) || enabled != target) break;
        }
        std::cout << "OK" << std::endl;
        result = 0;
    } while (false);
    return result;
}

// VSync ("Wait for Vertical Refresh") is a per-GPU driver setting, not per-game.
// The caller (VsyncSessionManager) is responsible for restoring the original mode.
static int RunVsync(ADLXHelper& helper, const std::string& command, int requestedMode)
{
    int result = 3;
    ADLX_RESULT res;
    do
    {
        auto system = helper.GetSystemServices();
        if (system == nullptr) break;
        IADLXGPUListPtr gpus;
        res = system->GetGPUs(&gpus);
        if (ADLX_FAILED(res) || gpus == nullptr) break;
        // Fail closed with several AMD GPUs (e.g. iGPU + dGPU): we can't tell which one the game uses.
        if ((gpus->End() - gpus->Begin()) != 1) { result = 4; break; }
        IADLXGPUPtr gpu;
        res = gpus->At(gpus->Begin(), &gpu);
        if (ADLX_FAILED(res) || gpu == nullptr) break;
        IADLX3DSettingsServicesPtr d3dSettings;
        res = system->Get3DSettingsServices(&d3dSettings);
        if (ADLX_FAILED(res) || d3dSettings == nullptr) break;
        IADLX3DWaitForVerticalRefreshPtr vsync;
        res = d3dSettings->GetWaitForVerticalRefresh(gpu, &vsync);
        if (ADLX_FAILED(res) || vsync == nullptr) break;
        adlx_bool supported = false;
        res = vsync->IsSupported(&supported);
        if (ADLX_FAILED(res) || !supported) { result = 5; break; }
        ADLX_WAIT_FOR_VERTICAL_REFRESH_MODE mode = WFVR_ALWAYS_OFF;
        res = vsync->GetMode(&mode);
        if (ADLX_FAILED(res)) break;
        if (command == "vsync-state")
        {
            std::cout << static_cast<int>(mode) << std::endl;
            result = 0;
            break;
        }
        auto target = static_cast<ADLX_WAIT_FOR_VERTICAL_REFRESH_MODE>(requestedMode);
        if (mode != target)
        {
            res = vsync->SetMode(target);
            if (ADLX_FAILED(res)) break;
            res = vsync->GetMode(&mode);   // confirm it took effect
            if (ADLX_FAILED(res) || mode != target) break;
        }
        std::cout << "OK" << std::endl;
        result = 0;
    } while (false);
    return result;
}

int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    std::string command(argv[1]);
    bool isFreeSync = command == "state" || command == "on" || command == "off";
    bool isVsyncGet = command == "vsync-state";
    bool isVsyncSet = command == "vsync-set";
    if (!isFreeSync && !isVsyncGet && !isVsyncSet) return 2;
    if ((isFreeSync || isVsyncGet) && argc != 2) return 2;
    int requestedMode = -1;
    if (isVsyncSet)
    {
        if (argc != 3) return 2;
        std::string arg(argv[2]);
        if (arg.size() != 1 || arg[0] < '0' || arg[0] > '3') return 2;
        requestedMode = arg[0] - '0';
    }
    ADLXHelper helper;
    ADLX_RESULT res = helper.Initialize();
    if (ADLX_FAILED(res)) return 3;
    int result;
    { // Scope: release ADLX smart pointers before unloading driver DLL.
        result = isFreeSync ? RunFreeSync(helper, command) : RunVsync(helper, command, requestedMode);
    }
    helper.Terminate();
    return result;
}
