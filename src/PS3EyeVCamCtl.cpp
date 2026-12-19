#include "Common.h"
#include "Ps3EyeWinUsb.h"

#include <setupapi.h>
#include <sddl.h>
#include <aclapi.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace ps3vcam;

namespace {

constexpr const wchar_t* kInstallDir   = L"C:\\Program Files\\PS3EyeOnDemand";
constexpr const wchar_t* kInstalledDll = L"C:\\Program Files\\PS3EyeOnDemand\\PS3EyeVCam.dll";
constexpr const wchar_t* kProgramData  = L"C:\\ProgramData\\PS3EyeOnDemand";

bool GrantSettingsRegAccess() {
    HKEY key = nullptr;
    LSTATUS st = RegCreateKeyExW(HKEY_LOCAL_MACHINE, kSettingsRegPath, 0, nullptr, 0,
                                 KEY_ALL_ACCESS, nullptr, &key, nullptr);
    if (st != ERROR_SUCCESS)
        return false;
    RegCloseKey(key);

    // Allow SYSTEM, Admins, LOCAL SERVICE, and regular Users to read/write settings
    // so PS3EyeSettings.exe can adjust Exposure/Gain live without needing UAC!
    PSECURITY_DESCRIPTOR sd = nullptr;
    const wchar_t* sddl = L"D:(A;CI;GA;;;SY)(A;CI;GA;;;BA)(A;CI;GR;;;LS)(A;CI;GRGW;;;BU)";
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, nullptr))
        return false;
    BOOL daclPresent = FALSE, daclDefaulted = FALSE;
    PACL dacl = nullptr;
    bool ok = false;
    if (GetSecurityDescriptorDacl(sd, &daclPresent, &dacl, &daclDefaulted) && daclPresent) {
        std::wstring objName = std::wstring(L"MACHINE\\") + kSettingsRegPath;
        DWORD res = SetNamedSecurityInfoW(
            const_cast<LPWSTR>(objName.c_str()), SE_REGISTRY_KEY,
            DACL_SECURITY_INFORMATION, nullptr, nullptr, dacl, nullptr);
        ok = (res == ERROR_SUCCESS);
    }
    LocalFree(sd);
    return ok;
}

void RenameVirtualCameraFriendlyName() {
    // Strip the " (Windows Virtual Camera)" suffix appended by Windows 11 mfsensorgroup.dll
    // across all three KS camera device interface categories + SWD\VCAMDEVAPI enum node.
    static const wchar_t* kCategories[] = {
        L"SYSTEM\\CurrentControlSet\\Control\\DeviceClasses\\{65e8773d-8f56-11d0-a3b9-00a0c9223196}",
        L"SYSTEM\\CurrentControlSet\\Control\\DeviceClasses\\{6994ad05-93ef-11d0-a3cc-00a0c9223196}",
        L"SYSTEM\\CurrentControlSet\\Control\\DeviceClasses\\{e5323777-f976-4f5b-9b55-b94699c46e44}",
    };

    const DWORD nameBytes = static_cast<DWORD>((wcslen(kVCamFriendlyName) + 1) * sizeof(wchar_t));
    std::wstring matchedSwdId;

    for (const wchar_t* catPath : kCategories) {
        HKEY hCat = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, catPath, 0, KEY_READ, &hCat) != ERROR_SUCCESS)
            continue;
        wchar_t devKeyName[512];
        for (DWORD i = 0; ; ++i) {
            DWORD len = 512;
            if (RegEnumKeyExW(hCat, i, devKeyName, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                break;
            if (!wcsstr(devKeyName, L"VCAMDEVAPI"))
                continue;
            HKEY hDev = nullptr;
            if (RegOpenKeyExW(hCat, devKeyName, 0, KEY_READ, &hDev) != ERROR_SUCCESS)
                continue;
            wchar_t refName[256];
            for (DWORD j = 0; ; ++j) {
                DWORD rlen = 256;
                if (RegEnumKeyExW(hDev, j, refName, &rlen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                    break;
                std::wstring dpPath = std::wstring(refName) + L"\\Device Parameters";
                HKEY hDp = nullptr;
                if (RegOpenKeyExW(hDev, dpPath.c_str(), 0, KEY_READ | KEY_WRITE, &hDp) == ERROR_SUCCESS) {
                    wchar_t curName[256]{};
                    DWORD curBytes = sizeof(curName), type = 0;
                    if (RegQueryValueExW(hDp, L"FriendlyName", nullptr, &type,
                                         reinterpret_cast<BYTE*>(curName), &curBytes) == ERROR_SUCCESS &&
                        type == REG_SZ && wcsstr(curName, L"PS3 Eye Camera")) {
                        RegSetValueExW(hDp, L"FriendlyName", 0, REG_SZ,
                                       reinterpret_cast<const BYTE*>(kVCamFriendlyName), nameBytes);
                        wprintf(L"[OK] Renamed '%s' -> '%s'\n", curName, kVCamFriendlyName);
                        // Extract SWD instance id (between VCAMDEVAPI# and #{)
                        const wchar_t* p1 = wcsstr(devKeyName, L"VCAMDEVAPI#");
                        if (p1) {
                            p1 += 11;
                            const wchar_t* p2 = wcsstr(p1, L"#{");
                            if (p2) matchedSwdId.assign(p1, p2);
                        }
                    }
                    RegCloseKey(hDp);
                }
            }
            RegCloseKey(hDev);
        }
        RegCloseKey(hCat);
    }

    if (!matchedSwdId.empty()) {
        std::wstring enumPath = L"SYSTEM\\CurrentControlSet\\Enum\\SWD\\VCAMDEVAPI\\" + matchedSwdId;
        HKEY hEnum = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, enumPath.c_str(), 0, KEY_WRITE, &hEnum) == ERROR_SUCCESS) {
            RegSetValueExW(hEnum, L"FriendlyName", 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(kVCamFriendlyName), nameBytes);
            RegCloseKey(hEnum);
        }
    }
}

bool GrantLocalServiceDirAccess(const wchar_t* dirPath) {
    CreateDirectoryW(dirPath, nullptr);
    PSECURITY_DESCRIPTOR sd = nullptr;
    // SY=Full, BA=Full, LS=Modify/Full, BU=Read
    const wchar_t* sddl = L"D:(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)(A;OICI;GA;;;LS)(A;OICI;GRGX;;;BU)";
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, nullptr))
        return false;
    BOOL daclPresent = FALSE, daclDefaulted = FALSE;
    PACL dacl = nullptr;
    bool ok = false;
    if (GetSecurityDescriptorDacl(sd, &daclPresent, &dacl, &daclDefaulted) && daclPresent) {
        DWORD res = SetNamedSecurityInfoW(
            const_cast<LPWSTR>(dirPath), SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION, nullptr, nullptr, dacl, nullptr);
        ok = (res == ERROR_SUCCESS);
    }
    LocalFree(sd);
    return ok;
}

bool GrantUsbLocalServiceAcl() {
    GUID guid = kPs3EyeWinUsbGuid;
    HDEVINFO devInfo = SetupDiGetClassDevsW(&guid, nullptr, nullptr,
                                            DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devInfo == INVALID_HANDLE_VALUE) {
        wprintf(L"[ERR] SetupDiGetClassDevsW failed (%lu)\n", GetLastError());
        return false;
    }

    // Grant SYSTEM/Admins Full, LOCAL SERVICE (Frame Server) & Everyone Read/Write
    const wchar_t* sddl = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;LS)(A;;GRGW;;;WD)";
    bool anyFound = false;
    bool allOk = true;

    SP_DEVINFO_DATA devData{};
    devData.cbSize = sizeof(devData);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(devInfo, i, &devData); ++i) {
        anyFound = true;
        wchar_t instId[256]{};
        SetupDiGetDeviceInstanceIdW(devInfo, &devData, instId, 256, nullptr);
        wprintf(L"[INFO] Setting WinUSB SDDL on %s\n", instId);

        if (!SetupDiSetDeviceRegistryPropertyW(
                devInfo, &devData, SPDRP_SECURITY_SDS,
                reinterpret_cast<const BYTE*>(sddl),
                static_cast<DWORD>((wcslen(sddl) + 1) * sizeof(wchar_t)))) {
            wprintf(L"[ERR] SetupDiSetDeviceRegistryPropertyW(SPDRP_SECURITY_SDS) failed (%lu)\n", GetLastError());
            allOk = false;
            continue;
        }

        // Cycle the device node so the new security descriptor takes effect immediately!
        SP_PROPCHANGE_PARAMS pcp{};
        pcp.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
        pcp.ClassInstallHeader.InstallFunction = DIF_PROPERTYCHANGE;
        pcp.StateChange = DICS_PROPCHANGE;
        pcp.Scope = DICS_FLAG_GLOBAL;
        pcp.HwProfile = 0;
        if (SetupDiSetClassInstallParamsW(devInfo, &devData, &pcp.ClassInstallHeader, sizeof(pcp))) {
            if (!SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, devInfo, &devData)) {
                wprintf(L"[WARN] Device restart returned %lu (replug camera if needed)\n", GetLastError());
            } else {
                wprintf(L"[OK] WinUSB device restarted with LOCAL SERVICE permission.\n");
            }
        }
    }

    SetupDiDestroyDeviceInfoList(devInfo);
    if (!anyFound) {
        wprintf(L"[ERR] No PS3 Eye WinUSB device found (GUID {4BCC4C51-...}). Is PS3 Eye plugged in?\n");
        return false;
    }
    return allOk;
}

bool RegisterComDll(const wchar_t* dllPath) {
    wchar_t keyPath[128]{};
    swprintf_s(keyPath, L"Software\\Classes\\CLSID\\%s", kVCamClsidString);

    HKEY key = nullptr;
    LSTATUS st = RegCreateKeyExW(HKEY_LOCAL_MACHINE, keyPath, 0, nullptr, 0,
                                 KEY_WRITE, nullptr, &key, nullptr);
    if (st != ERROR_SUCCESS) {
        wprintf(L"[ERR] RegCreateKeyExW CLSID failed (%ld)\n", st);
        return false;
    }

    const wchar_t desc[] = L"PS3 Eye On-Demand Virtual Camera Media Source";
    RegSetValueExW(key, nullptr, 0, REG_SZ,
                   reinterpret_cast<const BYTE*>(desc), sizeof(desc));

    HKEY inproc = nullptr;
    st = RegCreateKeyExW(key, L"InprocServer32", 0, nullptr, 0,
                         KEY_WRITE, nullptr, &inproc, nullptr);
    if (st == ERROR_SUCCESS) {
        RegSetValueExW(inproc, nullptr, 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(dllPath),
                       static_cast<DWORD>((wcslen(dllPath) + 1) * sizeof(wchar_t)));
        const wchar_t threading[] = L"Both";
        RegSetValueExW(inproc, L"ThreadingModel", 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(threading), sizeof(threading));
        RegCloseKey(inproc);
    }
    RegCloseKey(key);
    return st == ERROR_SUCCESS;
}

HRESULT OpenOrCreateSystemVCam(IMFVirtualCamera_Min** outVCam) {
    HMODULE hMod = LoadLibraryW(L"mfsensorgroup.dll");
    if (!hMod) {
        wprintf(L"[ERR] mfsensorgroup.dll not found (Windows 11 required)\n");
        return HRESULT_FROM_WIN32(GetLastError());
    }
    auto pfn = reinterpret_cast<PFN_MFCreateVirtualCamera>(
        GetProcAddress(hMod, "MFCreateVirtualCamera"));
    if (!pfn) {
        wprintf(L"[ERR] MFCreateVirtualCamera export not found\n");
        return E_NOTIMPL;
    }

    return pfn(
        MFVirtualCameraType_SoftwareCameraSource,
        MFVirtualCameraLifetime_System,
        MFVirtualCameraAccess_AllUsers,
        kVCamFriendlyName,
        kVCamClsidString,
        nullptr,
        0,
        outVCam);
}

int DoTestUsb() {
    wprintf(L"[INFO] Searching for PS3 Eye WinUSB device...\n");
    std::wstring path = Ps3EyeWinUsb::FindDevicePath();
    if (path.empty()) {
        wprintf(L"[ERR] PS3 Eye WinUSB device not found.\n");
        return 1;
    }
    wprintf(L"[INFO] Found: %s\n", path.c_str());

    Ps3EyeWinUsb cam;
    Ps3EyeSettings s = LoadPersistedSettings();
    if (!cam.Start(640, 480, 75, s)) {
        wprintf(L"[ERR] Failed to start PS3 Eye (Win32 err=%lu)\n", cam.LastError());
        return 1;
    }
    wprintf(L"[OK] Streaming started: %ux%u @ %uHz\n", cam.Width(), cam.Height(), cam.ActualFps());

    std::vector<uint8_t> yuy2(Yuy2Bytes(640, 480));
    uint64_t seq = 0;
    int gotFrames = 0;
    const ULONGLONG t0 = GetTickCount64();
    while (GetTickCount64() - t0 < 2000) {
        uint64_t newSeq = seq;
        if (cam.GetNextFrameYuy2(yuy2.data(), 640, 480, seq, newSeq, 250)) {
            seq = newSeq;
            ++gotFrames;
        }
    }
    const double elapsedSec = static_cast<double>(GetTickCount64() - t0) / 1000.0;
    const uint64_t completed = cam.FramesCompleted();
    const uint64_t dropped = cam.FramesDropped();

    cam.Stop();
    wprintf(L"[OK] Stopped cleanly! Elapsed=%.2fs, FramesDelivered=%d (%.1f FPS), TotalUsbFrames=%llu, Dropped=%llu\n",
            elapsedSec, gotFrames, gotFrames / elapsedSec, completed, dropped);
    return gotFrames > 50 ? 0 : 2;
}

int DoInstall(const wchar_t* selfExePath) {
    std::wstring selfDir(selfExePath);
    size_t slash = selfDir.find_last_of(L"\\/");
    selfDir = (slash != std::wstring::npos) ? selfDir.substr(0, slash) : L".";
    std::wstring srcDll = selfDir + L"\\PS3EyeVCam.dll";

    if (GetFileAttributesW(srcDll.c_str()) == INVALID_FILE_ATTRIBUTES) {
        wprintf(L"[ERR] PS3EyeVCam.dll not found next to ctl exe: %s\n", srcDll.c_str());
        return 1;
    }

    CreateDirectoryW(kInstallDir, nullptr);
    GrantLocalServiceDirAccess(kProgramData);

    // Copy DLL & CLI tool to Program Files\PS3EyeOnDemand (skip if already running from install dir)
    if (_wcsicmp(srcDll.c_str(), kInstalledDll) != 0) {
        if (!CopyFileW(srcDll.c_str(), kInstalledDll, FALSE)) {
            wprintf(L"[ERR] CopyFileW to %s failed (%lu). Stop any camera app first.\n",
                    kInstalledDll, GetLastError());
            return 1;
        }
    }
    std::wstring dstCtl = std::wstring(kInstallDir) + L"\\PS3EyeVCamCtl.exe";
    if (_wcsicmp(selfExePath, dstCtl.c_str()) != 0) {
        CopyFileW(selfExePath, dstCtl.c_str(), FALSE);
    }
    std::wstring srcGui = selfDir + L"\\PS3EyeSettings.exe";
    std::wstring dstGui = std::wstring(kInstallDir) + L"\\PS3EyeSettings.exe";
    if (_wcsicmp(srcGui.c_str(), dstGui.c_str()) != 0 &&
        GetFileAttributesW(srcGui.c_str()) != INVALID_FILE_ATTRIBUTES) {
        CopyFileW(srcGui.c_str(), dstGui.c_str(), FALSE);
        wprintf(L"[OK] Installed Settings GUI to %s\n", dstGui.c_str());
    }
    wprintf(L"[OK] Installed DLL to %s\n", kInstalledDll);

    GrantSettingsRegAccess();

    if (!RegisterComDll(kInstalledDll))
        return 1;
    wprintf(L"[OK] Registered COM CLSID %s\n", kVCamClsidString);

    if (!GrantUsbLocalServiceAcl())
        return 1;

    // Wait briefly after device node cycle before registering virtual camera
    Sleep(500);

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        wprintf(L"[ERR] CoInitializeEx failed 0x%08X\n", hr);
        return 1;
    }
    hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr)) {
        wprintf(L"[ERR] MFStartup failed 0x%08X\n", hr);
        return 1;
    }

    IMFVirtualCamera_Min* vcam = nullptr;
    hr = OpenOrCreateSystemVCam(&vcam);
    if (FAILED(hr) || !vcam) {
        wprintf(L"[ERR] MFCreateVirtualCamera failed 0x%08X\n", hr);
        MFShutdown();
        return 1;
    }

    hr = vcam->Start(nullptr);
    if (FAILED(hr)) {
        wprintf(L"[ERR] IMFVirtualCamera::Start failed 0x%08X\n", hr);
        vcam->Release();
        MFShutdown();
        return 1;
    }

    // Release our reference WITHOUT calling Remove(): because lifetime is System,
    // the virtual camera stays permanently registered across exit and reboots!
    vcam->Shutdown();
    vcam->Release();
    MFShutdown();

    // Remove the " (Windows Virtual Camera)" suffix so apps see simply "PS3 Eye Camera"
    Sleep(300);
    RenameVirtualCameraFriendlyName();

    wprintf(L"[OK] System Virtual Camera '%s' registered! Zero background process needed.\n", kVCamFriendlyName);
    return 0;
}

int DoUninstall() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);

    IMFVirtualCamera_Min* vcam = nullptr;
    if (SUCCEEDED(OpenOrCreateSystemVCam(&vcam)) && vcam) {
        HRESULT hr = vcam->Remove();
        wprintf(L"[INFO] IMFVirtualCamera::Remove -> 0x%08X\n", hr);
        vcam->Shutdown();
        vcam->Release();
    }
    MFShutdown();

    wchar_t keyPath[128]{};
    swprintf_s(keyPath, L"Software\\Classes\\CLSID\\%s", kVCamClsidString);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, keyPath);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kSettingsRegPath);
    DeleteFileW(kInstalledDll);
    wprintf(L"[OK] Uninstalled PS3 Eye On-Demand Virtual Camera.\n");
    return 0;
}

int DoSettings(int argc, wchar_t** argv) {
    HKEY key = nullptr;
    LSTATUS st = RegCreateKeyExW(HKEY_LOCAL_MACHINE, kSettingsRegPath, 0, nullptr, 0,
                                 KEY_READ | KEY_WRITE, nullptr, &key, nullptr);
    if (st != ERROR_SUCCESS) {
        wprintf(L"[ERR] Cannot open HKLM\\%s (run as Admin to modify, err=%ld)\n", kSettingsRegPath, st);
        return 1;
    }

    auto setDword = [&](const wchar_t* name, DWORD val) {
        RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
    };

    for (int i = 2; i + 1 < argc; i += 2) {
        std::wstring k(argv[i]);
        DWORD v = static_cast<DWORD>(_wtoi(argv[i + 1]));
        if (k == L"--autogain") setDword(L"AutoGain", v ? 1 : 0);
        else if (k == L"--gain") setDword(L"Gain", v > 63 ? 63 : v);
        else if (k == L"--exposure") setDword(L"Exposure", v > 255 ? 255 : v);
        else if (k == L"--awb") setDword(L"AutoWhiteBalance", v ? 1 : 0);
        else if (k == L"--fliph") setDword(L"FlipH", v ? 1 : 0);
        else if (k == L"--flipv") setDword(L"FlipV", v ? 1 : 0);
    }
    RegCloseKey(key);

    Ps3EyeSettings s = LoadPersistedSettings();
    wprintf(L"Current settings: AutoGain=%d Gain=%u Exposure=%u AWB=%d FlipH=%d FlipV=%d\n",
            s.autoGain ? 1 : 0, s.gain, s.exposure, s.autoWhiteBalance ? 1 : 0,
            s.flipH ? 1 : 0, s.flipV ? 1 : 0);
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        wprintf(L"Usage:\n"
                L"  PS3EyeVCamCtl.exe --test-usb\n"
                L"  PS3EyeVCamCtl.exe --install     (Admin)\n"
                L"  PS3EyeVCamCtl.exe --uninstall   (Admin)\n"
                L"  PS3EyeVCamCtl.exe --grant-acl   (Admin)\n"
                L"  PS3EyeVCamCtl.exe --settings [--autogain 0|1] [--gain 0..63] [--exposure 0..255] [--awb 0|1]\n");
        return 0;
    }

    std::wstring cmd(argv[1]);
    if (cmd == L"--test-usb")   return DoTestUsb();
    if (cmd == L"--install")    return DoInstall(argv[0]);
    if (cmd == L"--uninstall")  return DoUninstall();
    if (cmd == L"--grant-acl")  return GrantUsbLocalServiceAcl() ? 0 : 1;
    if (cmd == L"--settings")   return DoSettings(argc, argv);

    wprintf(L"Unknown command: %s\n", cmd.c_str());
    return 1;
}
