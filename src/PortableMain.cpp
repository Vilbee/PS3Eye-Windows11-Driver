#include "Common.h"
#include "Localization.h"
#include "Ps3EyeWinUsb.h"

#include <mfreadwrite.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <setupapi.h>
#include <aclapi.h>
#include <sddl.h>
#include <wincrypt.h>
#include <mssip.h>
#include <mscat.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <atomic>
#include <mutex>
#include <thread>

using namespace ps3vcam;

namespace {

constexpr int kWinW = 920;
constexpr int kWinH = 610;
constexpr int kPreviewX = 18;
constexpr int kPreviewY = 18;
constexpr int kPreviewW = 560;
constexpr int kPreviewH = 420;
constexpr int kPanelX   = 598;
constexpr int kPanelW   = 296;

constexpr int kResIcon = 101;
constexpr int kResDll  = 201;
constexpr int kResInf  = 204;

constexpr const wchar_t* kPortableTempDir = L"C:\\ProgramData\\PS3EyeCameraPortable";

constexpr UINT WM_APP_NEW_FRAME = WM_APP + 1;
constexpr UINT WM_APP_STATUS    = WM_APP + 2;

enum ControlId {
    ID_BTN_LANG = 1000,
    ID_CMB_RES,
    ID_CMB_FPS,
    ID_CHK_AUTOGAIN,
    ID_SLD_GAIN,
    ID_LBL_GAIN_VAL,
    ID_SLD_EXPOSURE,
    ID_LBL_EXP_VAL,
    ID_CHK_AWB,
    ID_SLD_RED,
    ID_LBL_RED_VAL,
    ID_SLD_GREEN,
    ID_LBL_GREEN_VAL,
    ID_SLD_BLUE,
    ID_LBL_BLUE_VAL,
    ID_CHK_FLIPH,
    ID_CHK_FLIPV,
    ID_BTN_RESET,
    ID_LBL_STATUS,
};

constexpr uint32_t kVgaFps[]  = { 75, 60, 50, 40, 30 };
constexpr uint32_t kQvgaFps[] = { 187, 150, 125, 100, 90, 75, 60, 30 };

constexpr COLORREF kBgColor   = RGB(26, 26, 30);
constexpr COLORREF kCardColor = RGB(36, 36, 42);
constexpr COLORREF kTextColor = RGB(236, 236, 240);
constexpr COLORREF kMutedText = RGB(160, 164, 174);

HINSTANCE g_hInst = nullptr;
HBRUSH g_bgBrush   = nullptr;
HBRUSH g_cardBrush = nullptr;
HFONT  g_font      = nullptr;
HFONT  g_fontBold  = nullptr;

HWND g_hwnd = nullptr;
HWND g_lblHeader = nullptr, g_btnLang = nullptr;
HWND g_lblRes = nullptr, g_lblFps = nullptr, g_cmbRes = nullptr, g_cmbFps = nullptr;
HWND g_chkAutoGain = nullptr, g_lblAutoGain = nullptr;
HWND g_lblGain = nullptr, g_sldGain = nullptr, g_lblGainVal = nullptr;
HWND g_lblExp = nullptr, g_sldExp = nullptr, g_lblExpVal = nullptr;
HWND g_chkAwb = nullptr, g_lblAwb = nullptr;
HWND g_lblRed = nullptr, g_sldRed = nullptr, g_lblRedVal = nullptr;
HWND g_lblGreen = nullptr, g_sldGreen = nullptr, g_lblGreenVal = nullptr;
HWND g_lblBlue = nullptr, g_sldBlue = nullptr, g_lblBlueVal = nullptr;
HWND g_chkFlipH = nullptr, g_lblFlipH = nullptr;
HWND g_chkFlipV = nullptr, g_lblFlipV = nullptr;
HWND g_btnReset = nullptr, g_lblStatus = nullptr;

Ps3EyeSettings g_settings{};
PreferredMode  g_mode{};
AppLang        g_lang = AppLang::English;
const SettingsStrings* g_str = nullptr;
bool g_updatingUi = false;

IMFVirtualCamera_Min* g_sessionVCam = nullptr;
bool g_portableRegistered = false;
std::wstring g_extractedDllPath;
std::wstring g_extractedInfPath;
std::wstring g_extractedCatPath;

std::atomic<bool>     g_previewRunning{ false };
std::atomic<uint32_t> g_modeSwitchGen{ 0 };
std::thread           g_previewThread;
std::mutex            g_frameMutex;
std::vector<uint8_t>  g_rgbFrame;
int                   g_frameW = 0;
int                   g_frameH = 0;
wchar_t               g_statusText[180] = L"";

struct SIGNER_FILE_INFO_M { DWORD cbSize; LPCWSTR pwszFileName; HANDLE hFile; };
struct SIGNER_SUBJECT_INFO_M { DWORD cbSize; DWORD* pdwIndex; DWORD dwSubjectChoice; union { SIGNER_FILE_INFO_M* pSignerFileInfo; void* pBlob; }; };
struct SIGNER_CERT_STORE_INFO_M { DWORD cbSize; PCCERT_CONTEXT pSigningCert; DWORD dwCertPolicy; HCERTSTORE hCertStore; };
struct SIGNER_CERT_M { DWORD cbSize; DWORD dwCertChoice; union { LPCWSTR pwszSpcFile; SIGNER_CERT_STORE_INFO_M* pCertStoreInfo; void* pSpcChainInfo; }; HWND hwnd; };
struct SIGNER_SIGNATURE_INFO_M { DWORD cbSize; ALG_ID algidHash; DWORD dwAttrChoice; union { void* pAttrAuthcode; }; PCRYPT_ATTRIBUTES psAuthenticated; PCRYPT_ATTRIBUTES psUnauthenticated; };
typedef HRESULT(WINAPI* PFN_SignerSign)(SIGNER_SUBJECT_INFO_M*, SIGNER_CERT_M*, SIGNER_SIGNATURE_INFO_M*, void*, LPCWSTR, LPCWSTR, LPVOID);

bool ExtractRes(int resId, const std::wstring& dstPath) {
    HRSRC hRes = FindResourceW(g_hInst, MAKEINTRESOURCEW(resId), RT_RCDATA);
    if (!hRes) return false;
    HGLOBAL hMem = LoadResource(g_hInst, hRes);
    if (!hMem) return false;
    DWORD sz = SizeofResource(g_hInst, hRes);
    const void* data = LockResource(hMem);
    if (!data || sz == 0) return false;
    HANDLE hf = CreateFileW(dstPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(hf, data, sz, &written, nullptr);
    CloseHandle(hf);
    return ok && written == sz;
}

void GrantDirLocalService(const wchar_t* dirPath) {
    CreateDirectoryW(dirPath, nullptr);
    PSECURITY_DESCRIPTOR sd = nullptr;
    const wchar_t* sddl = L"D:(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)(A;OICI;GA;;;LS)(A;OICI;GRGX;;;BU)";
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, nullptr)) {
        BOOL present = FALSE, def = FALSE;
        PACL dacl = nullptr;
        if (GetSecurityDescriptorDacl(sd, &present, &dacl, &def) && present) {
            SetNamedSecurityInfoW(const_cast<LPWSTR>(dirPath), SE_FILE_OBJECT,
                                  DACL_SECURITY_INFORMATION, nullptr, nullptr, dacl, nullptr);
        }
        LocalFree(sd);
    }
}

void GrantUsbLocalServiceAcl() {
    GUID guid = kPs3EyeWinUsbGuid;
    HDEVINFO devInfo = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devInfo == INVALID_HANDLE_VALUE) return;
    const wchar_t* sddl = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;LS)(A;;GRGW;;;WD)";
    SP_DEVINFO_DATA devData{};
    devData.cbSize = sizeof(devData);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(devInfo, i, &devData); ++i) {
        if (SetupDiSetDeviceRegistryPropertyW(devInfo, &devData, SPDRP_SECURITY_SDS,
                                              reinterpret_cast<const BYTE*>(sddl),
                                              static_cast<DWORD>((wcslen(sddl) + 1) * sizeof(wchar_t)))) {
            SP_PROPCHANGE_PARAMS pcp{};
            pcp.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
            pcp.ClassInstallHeader.InstallFunction = DIF_PROPERTYCHANGE;
            pcp.StateChange = DICS_PROPCHANGE;
            pcp.Scope = DICS_FLAG_GLOBAL;
            if (SetupDiSetClassInstallParamsW(devInfo, &devData, &pcp.ClassInstallHeader, sizeof(pcp))) {
                SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, devInfo, &devData);
            }
        }
    }
    SetupDiDestroyDeviceInfoList(devInfo);
}

void EnsureWinUsbInstalled(const std::wstring& infPath, const std::wstring& catPath) {
    if (!Ps3EyeWinUsb::FindDevicePath().empty()) {
        GrantUsbLocalServiceAcl();
        return;
    }

    HANDLE hCat = CryptCATOpen(const_cast<LPWSTR>(catPath.c_str()),
                               CRYPTCAT_OPEN_CREATENEW, 0, CRYPTCAT_VERSION_2, 0);
    if (hCat == INVALID_HANDLE_VALUE) return;

    const wchar_t* osVal = L"2:6.3,2:10.0";
    CryptCATPutCatAttrInfo(hCat, const_cast<LPWSTR>(L"OS"),
                           CRYPTCAT_ATTR_AUTHENTICATED | CRYPTCAT_ATTR_NAMEASCII | CRYPTCAT_ATTR_DATAASCII,
                           static_cast<DWORD>((wcslen(osVal) + 1) * sizeof(wchar_t)),
                           reinterpret_cast<BYTE*>(const_cast<wchar_t*>(osVal)));
    const wchar_t* hwidVal = L"usb\\vid_1415&pid_2000&mi_00";
    CryptCATPutCatAttrInfo(hCat, const_cast<LPWSTR>(L"HWID1"),
                           CRYPTCAT_ATTR_AUTHENTICATED | CRYPTCAT_ATTR_NAMEASCII | CRYPTCAT_ATTR_DATAASCII,
                           static_cast<DWORD>((wcslen(hwidVal) + 1) * sizeof(wchar_t)),
                           reinterpret_cast<BYTE*>(const_cast<wchar_t*>(hwidVal)));

    GUID sipGuid{};
    SIP_DISPATCH_INFO sip{};
    sip.cbSize = sizeof(sip);
    if (CryptSIPRetrieveSubjectGuidForCatalogFile(infPath.c_str(), nullptr, &sipGuid) &&
        CryptSIPLoad(&sipGuid, 0, &sip)) {
        SIP_SUBJECTINFO subj{};
        subj.cbSize = sizeof(subj);
        subj.pgSubjectType = &sipGuid;
        subj.pwsFileName = infPath.c_str();
        subj.pwsDisplayName = L"ps3eye_winusb.inf";
        subj.DigestAlgorithm.pszObjId = const_cast<LPSTR>(szOID_NIST_sha256);
        subj.dwFlags = SPC_INC_PE_RESOURCES_FLAG | SPC_INC_PE_IMPORT_ADDR_TABLE_FLAG | MSSIP_FLAGS_PROHIBIT_RESIZE_ON_CREATE;

        DWORD cbInd = 0;
        sip.pfCreate(&subj, &cbInd, nullptr);
        std::vector<BYTE> indBuf(cbInd);
        auto* ind = reinterpret_cast<SIP_INDIRECT_DATA*>(indBuf.data());
        if (sip.pfCreate(&subj, &cbInd, ind)) {
            wchar_t tag[128]{};
            for (DWORD i = 0; i < ind->Digest.cbData && i < 60; ++i)
                swprintf_s(tag + i * 2, 3, L"%02X", ind->Digest.pbData[i]);
            CRYPTCATMEMBER* mem = CryptCATPutMemberInfo(hCat, const_cast<LPWSTR>(infPath.c_str()),
                                                        tag, &sipGuid, 0x200, cbInd, indBuf.data());
            if (mem) {
                const wchar_t* fn = L"ps3eye_winusb.inf";
                CryptCATPutAttrInfo(hCat, mem, const_cast<LPWSTR>(L"File"),
                                    CRYPTCAT_ATTR_AUTHENTICATED | CRYPTCAT_ATTR_NAMEASCII | CRYPTCAT_ATTR_DATAASCII,
                                    static_cast<DWORD>((wcslen(fn) + 1) * sizeof(wchar_t)),
                                    reinterpret_cast<BYTE*>(const_cast<wchar_t*>(fn)));
                CryptCATPutAttrInfo(hCat, mem, const_cast<LPWSTR>(L"OSAttr"),
                                    CRYPTCAT_ATTR_AUTHENTICATED | CRYPTCAT_ATTR_NAMEASCII | CRYPTCAT_ATTR_DATAASCII,
                                    static_cast<DWORD>((wcslen(osVal) + 1) * sizeof(wchar_t)),
                                    reinterpret_cast<BYTE*>(const_cast<wchar_t*>(osVal)));
            }
        }
    }
    BOOL persisted = CryptCATPersistStore(hCat);
    CryptCATClose(hCat);
    if (!persisted) return;

    const wchar_t* kKeyName = L"PS3EyePortableTmpKey";
    HCRYPTPROV hProv = 0; HCRYPTKEY hKey = 0;
    CryptAcquireContextW(&hProv, kKeyName, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET);
    if (!CryptAcquireContextW(&hProv, kKeyName, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET)) return;
    if (CryptGenKey(hProv, AT_SIGNATURE, (2048 << 16) | CRYPT_EXPORTABLE, &hKey)) {
        BYTE nb[256]; DWORD cb = sizeof(nb);
        CertStrToNameW(X509_ASN_ENCODING, L"CN=PS3 Eye Camera WinUSB Driver (Mahmut)", CERT_X500_NAME_STR, nullptr, nb, &cb, nullptr);
        CERT_NAME_BLOB sn{ cb, nb };
        CRYPT_KEY_PROV_INFO kpi{};
        kpi.pwszContainerName = const_cast<LPWSTR>(kKeyName);
        kpi.pwszProvName = const_cast<LPWSTR>(MS_ENH_RSA_AES_PROV_W);
        kpi.dwProvType = PROV_RSA_AES; kpi.dwKeySpec = AT_SIGNATURE;
        CRYPT_ALGORITHM_IDENTIFIER sa{}; sa.pszObjId = const_cast<LPSTR>(szOID_RSA_SHA256RSA);
        LPSTR oid = const_cast<LPSTR>(szOID_PKIX_KP_CODE_SIGNING);
        CERT_ENHKEY_USAGE eku{ 1, &oid };
        BYTE eb[128]; DWORD ceb = sizeof(eb);
        CryptEncodeObject(X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, &eku, eb, &ceb);
        CERT_EXTENSION ext{ const_cast<LPSTR>(szOID_ENHANCED_KEY_USAGE), FALSE, { ceb, eb } };
        CERT_EXTENSIONS exts{ 1, &ext };
        SYSTEMTIME st0{}, st1{}; GetSystemTime(&st0); st1 = st0; st1.wYear += 20;
        PCCERT_CONTEXT cert = CertCreateSelfSignCertificate(hProv, &sn, 0, &kpi, &sa, &st0, &st1, &exts);
        if (cert) {
            for (const wchar_t* sname : { L"Root", L"TrustedPublisher" }) {
                HCERTSTORE st = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_LOCAL_MACHINE, sname);
                if (st) { CertAddCertificateContextToStore(st, cert, CERT_STORE_ADD_REPLACE_EXISTING, nullptr); CertCloseStore(st, 0); }
            }
            HMODULE hMs = LoadLibraryW(L"mssign32.dll");
            auto pSign = hMs ? reinterpret_cast<PFN_SignerSign>(GetProcAddress(hMs, "SignerSign")) : nullptr;
            if (pSign) {
                DWORD idx = 0;
                SIGNER_FILE_INFO_M fi{ sizeof(fi), catPath.c_str(), nullptr };
                SIGNER_SUBJECT_INFO_M si{ sizeof(si), &idx, 1, { &fi } };
                SIGNER_CERT_STORE_INFO_M csi{ sizeof(csi), cert, 2, nullptr };
                SIGNER_CERT_M sc{ sizeof(sc), 2, {}, nullptr }; sc.pCertStoreInfo = &csi;
                SIGNER_SIGNATURE_INFO_M sgi{ sizeof(sgi), CALG_SHA_256, 0, { nullptr }, nullptr, nullptr };
                pSign(&si, &sc, &sgi, nullptr, nullptr, nullptr, nullptr);
            }
            if (hMs) FreeLibrary(hMs);
            CertFreeCertificateContext(cert);
        }
        CryptDestroyKey(hKey);
    }
    CryptReleaseContext(hProv, 0);
    CryptAcquireContextW(&hProv, kKeyName, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET);

    wchar_t sysDir[MAX_PATH]{};
    GetSystemDirectoryW(sysDir, MAX_PATH);
    std::wstring cmd = std::wstring(L"\"") + sysDir + L"\\pnputil.exe\" /add-driver \"" + infPath + L"\" /install";
    STARTUPINFOW si{}; si.cb = sizeof(si); si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mc(cmd.begin(), cmd.end()); mc.push_back(L'\0');
    if (CreateProcessW(nullptr, mc.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 60000);
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    }
    Sleep(500);
    GrantUsbLocalServiceAcl();
}

void RenamePortableFriendlyName() {
    static const wchar_t* kCategories[] = {
        L"SYSTEM\\CurrentControlSet\\Control\\DeviceClasses\\{65e8773d-8f56-11d0-a3b9-00a0c9223196}",
        L"SYSTEM\\CurrentControlSet\\Control\\DeviceClasses\\{6994ad05-93ef-11d0-a3cc-00a0c9223196}",
        L"SYSTEM\\CurrentControlSet\\Control\\DeviceClasses\\{e5323777-f976-4f5b-9b55-b94699c46e44}",
    };
    const DWORD nameBytes = static_cast<DWORD>((wcslen(kVCamFriendlyName) + 1) * sizeof(wchar_t));
    for (const wchar_t* catPath : kCategories) {
        HKEY hCat = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, catPath, 0, KEY_READ, &hCat) != ERROR_SUCCESS) continue;
        wchar_t devKeyName[512];
        for (DWORD i = 0; ; ++i) {
            DWORD len = 512;
            if (RegEnumKeyExW(hCat, i, devKeyName, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            if (!wcsstr(devKeyName, L"VCAMDEVAPI")) continue;
            HKEY hDev = nullptr;
            if (RegOpenKeyExW(hCat, devKeyName, 0, KEY_READ, &hDev) != ERROR_SUCCESS) continue;
            wchar_t refName[256];
            for (DWORD j = 0; ; ++j) {
                DWORD rlen = 256;
                if (RegEnumKeyExW(hDev, j, refName, &rlen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
                std::wstring dpPath = std::wstring(refName) + L"\\Device Parameters";
                HKEY hDp = nullptr;
                if (RegOpenKeyExW(hDev, dpPath.c_str(), 0, KEY_READ | KEY_WRITE, &hDp) == ERROR_SUCCESS) {
                    wchar_t curName[256]{}; DWORD cb = sizeof(curName), type = 0;
                    if (RegQueryValueExW(hDp, L"FriendlyName", nullptr, &type, reinterpret_cast<BYTE*>(curName), &cb) == ERROR_SUCCESS &&
                        type == REG_SZ && wcsstr(curName, L"PS3 Eye Camera")) {
                        RegSetValueExW(hDp, L"FriendlyName", 0, REG_SZ,
                                       reinterpret_cast<const BYTE*>(kVCamFriendlyName), nameBytes);
                    }
                    RegCloseKey(hDp);
                }
            }
            RegCloseKey(hDev);
        }
        RegCloseKey(hCat);
    }
}

bool StartPortableSession() {
    GrantDirLocalService(kPortableTempDir);
    GrantDirLocalService(L"C:\\ProgramData\\PS3EyeOnDemand");

    g_extractedDllPath = std::wstring(kPortableTempDir) + L"\\PS3EyeVCam.dll";
    g_extractedInfPath = std::wstring(kPortableTempDir) + L"\\ps3eye_winusb.inf";
    g_extractedCatPath = std::wstring(kPortableTempDir) + L"\\ps3eye_winusb.cat";

    if (!ExtractRes(kResDll, g_extractedDllPath)) return false;
    ExtractRes(kResInf, g_extractedInfPath);
    EnsureWinUsbInstalled(g_extractedInfPath, g_extractedCatPath);

    // Register temporary Portable COM CLSID (distinct from installed CLSID)
    wchar_t keyPath[128]{};
    swprintf_s(keyPath, L"Software\\Classes\\CLSID\\%s", kVCamPortableClsidString);
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, keyPath, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return false;
    const wchar_t desc[] = L"PS3 Eye Camera Portable Session Source";
    RegSetValueExW(key, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(desc), sizeof(desc));
    HKEY inproc = nullptr;
    if (RegCreateKeyExW(key, L"InprocServer32", 0, nullptr, 0, KEY_WRITE, nullptr, &inproc, nullptr) == ERROR_SUCCESS) {
        RegSetValueExW(inproc, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(g_extractedDllPath.c_str()),
                       static_cast<DWORD>((g_extractedDllPath.size() + 1) * sizeof(wchar_t)));
        const wchar_t th[] = L"Both";
        RegSetValueExW(inproc, L"ThreadingModel", 0, REG_SZ, reinterpret_cast<const BYTE*>(th), sizeof(th));
        RegCloseKey(inproc);
    }
    RegCloseKey(key);
    g_portableRegistered = true;

    // Create Session-lifetime virtual camera (auto-cleans when portable app exits!)
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    HMODULE hMod = LoadLibraryW(L"mfsensorgroup.dll");
    auto pfn = hMod ? reinterpret_cast<PFN_MFCreateVirtualCamera>(GetProcAddress(hMod, "MFCreateVirtualCamera")) : nullptr;
    if (!pfn) return false;

    HRESULT hr = pfn(
        MFVirtualCameraType_SoftwareCameraSource,
        MFVirtualCameraLifetime_Session,
        MFVirtualCameraAccess_AllUsers,
        kVCamFriendlyName,
        kVCamPortableClsidString,
        nullptr, 0, &g_sessionVCam);
    if (FAILED(hr) || !g_sessionVCam) return false;

    hr = g_sessionVCam->Start(nullptr);
    if (FAILED(hr)) {
        g_sessionVCam->Release();
        g_sessionVCam = nullptr;
        return false;
    }

    Sleep(250);
    RenamePortableFriendlyName();
    return true;
}

void StopPortableSession() {
    if (g_sessionVCam) {
        g_sessionVCam->Stop();
        g_sessionVCam->Remove();
        g_sessionVCam->Shutdown();
        g_sessionVCam->Release();
        g_sessionVCam = nullptr;
    }
    MFShutdown();
    CoUninitialize();

    if (g_portableRegistered) {
        wchar_t keyPath[128]{};
        swprintf_s(keyPath, L"Software\\Classes\\CLSID\\%s", kVCamPortableClsidString);
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, keyPath);
        g_portableRegistered = false;
    }

    // Remove temporary portable files cleanly (schedule reboot cleanup if FrameServer holds DLL briefly)
    if (!g_extractedCatPath.empty()) DeleteFileW(g_extractedCatPath.c_str());
    if (!g_extractedInfPath.empty()) DeleteFileW(g_extractedInfPath.c_str());
    if (!g_extractedDllPath.empty() && !DeleteFileW(g_extractedDllPath.c_str())) {
        MoveFileExW(g_extractedDllPath.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
    if (!RemoveDirectoryW(kPortableTempDir)) {
        MoveFileExW(kPortableTempDir, nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
}

bool SaveAllToRegistry(const Ps3EyeSettings& s, const PreferredMode& m) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kSettingsRegPath, 0, nullptr, 0,
                        KEY_READ | KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return false;
    auto setDword = [&](const wchar_t* name, DWORD val) {
        RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
    };
    DWORD gen = 0, sz = sizeof(gen), type = 0;
    RegQueryValueExW(key, L"Generation", nullptr, &type, reinterpret_cast<BYTE*>(&gen), &sz);
    ++gen;
    setDword(L"DefaultWidth",     m.width);
    setDword(L"DefaultHeight",    m.height);
    setDword(L"DefaultFps",       m.fps);
    setDword(L"AutoGain",         s.autoGain ? 1 : 0);
    setDword(L"Gain",             s.gain);
    setDword(L"Exposure",         s.exposure);
    setDword(L"AutoWhiteBalance", s.autoWhiteBalance ? 1 : 0);
    setDword(L"RedBalance",       s.redBalance);
    setDword(L"GreenBalance",     s.greenBalance);
    setDword(L"BlueBalance",      s.blueBalance);
    setDword(L"FlipH",            s.flipH ? 1 : 0);
    setDword(L"FlipV",            s.flipV ? 1 : 0);
    setDword(L"Generation",       gen);
    RegCloseKey(key);
    return true;
}

inline uint8_t ClampByte(int v) { return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v)); }

void Nv12ToBgr32(const uint8_t* nv12, uint8_t* bgr, int w, int h) {
    const uint8_t* yPlane  = nv12;
    const uint8_t* uvPlane = nv12 + w * h;
    for (int y = 0; y < h; ++y) {
        const uint8_t* yRow  = yPlane + y * w;
        const uint8_t* uvRow = uvPlane + (y / 2) * w;
        uint8_t* dst = bgr + y * w * 4;
        for (int x = 0; x < w; ++x) {
            const int c = static_cast<int>(yRow[x]) - 16;
            const int d = static_cast<int>(uvRow[(x & ~1)]) - 128;
            const int e = static_cast<int>(uvRow[(x & ~1) + 1]) - 128;
            dst[0] = ClampByte((298 * c + 516 * d + 128) >> 8);
            dst[1] = ClampByte((298 * c - 100 * d - 208 * e + 128) >> 8);
            dst[2] = ClampByte((298 * c + 409 * e + 128) >> 8);
            dst[3] = 255;
            dst += 4;
        }
    }
}

void Yuy2ToBgr32(const uint8_t* yuy2, uint8_t* bgr, int w, int h) {
    const int pairs = (w * h) / 2;
    for (int i = 0; i < pairs; ++i) {
        const int y0 = static_cast<int>(yuy2[0]) - 16, u = static_cast<int>(yuy2[1]) - 128;
        const int y1 = static_cast<int>(yuy2[2]) - 16, v = static_cast<int>(yuy2[3]) - 128;
        yuy2 += 4;
        bgr[0] = ClampByte((298 * y0 + 516 * u + 128) >> 8);
        bgr[1] = ClampByte((298 * y0 - 100 * u - 208 * v + 128) >> 8);
        bgr[2] = ClampByte((298 * y0 + 409 * v + 128) >> 8);
        bgr[3] = 255;
        bgr[4] = ClampByte((298 * y1 + 516 * u + 128) >> 8);
        bgr[5] = ClampByte((298 * y1 - 100 * u - 208 * v + 128) >> 8);
        bgr[6] = ClampByte((298 * y1 + 409 * v + 128) >> 8);
        bgr[7] = 255;
        bgr += 8;
    }
}

void SetStatus(const wchar_t* msg) {
    {
        std::lock_guard<std::mutex> lk(g_frameMutex);
        wcsncpy_s(g_statusText, msg, _TRUNCATE);
    }
    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_STATUS, 0, 0);
}

void PreviewThreadProc() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);

    while (g_previewRunning.load(std::memory_order_acquire)) {
        const uint32_t myGen = g_modeSwitchGen.load(std::memory_order_acquire);
        const PreferredMode want = LoadPreferredMode();

        IMFAttributes* attr = nullptr;
        MFCreateAttributes(&attr, 1);
        attr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);

        IMFActivate** devs = nullptr;
        UINT32 count = 0;
        MFEnumDeviceSources(attr, &devs, &count);

        IMFMediaSource* src = nullptr;
        for (UINT32 i = 0; i < count; ++i) {
            WCHAR* name = nullptr; UINT32 cch = 0;
            devs[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &cch);
            if (name && wcsstr(name, L"PS3 Eye"))
                devs[i]->ActivateObject(IID_PPV_ARGS(&src));
            CoTaskMemFree(name);
            devs[i]->Release();
            if (src) {
                for (UINT32 j = i + 1; j < count; ++j) devs[j]->Release();
                break;
            }
        }
        CoTaskMemFree(devs);
        attr->Release();

        if (!src) {
            SetStatus(g_str->notFound);
            Sleep(800);
            continue;
        }

        IMFSourceReader* reader = nullptr;
        if (FAILED(MFCreateSourceReaderFromMediaSource(src, nullptr, &reader)) || !reader) {
            SetStatus(g_str->readerFailed);
            src->Shutdown(); src->Release();
            Sleep(800);
            continue;
        }

        for (DWORD mtIdx = 0; mtIdx < 64; ++mtIdx) {
            IMFMediaType* mt = nullptr;
            if (FAILED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, mtIdx, &mt)) || !mt) break;
            UINT32 w = 0, h = 0, fn = 0, fd = 1; GUID sub{};
            MFGetAttributeSize(mt, MF_MT_FRAME_SIZE, &w, &h);
            MFGetAttributeRatio(mt, MF_MT_FRAME_RATE, &fn, &fd);
            mt->GetGUID(MF_MT_SUBTYPE, &sub);
            if (w == want.width && h == want.height && (fd ? fn / fd : 0) == want.fps &&
                (IsEqualGUID(sub, MFVideoFormat_NV12) || IsEqualGUID(sub, MFVideoFormat_YUY2))) {
                reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, mt);
                mt->Release();
                break;
            }
            mt->Release();
        }

        IMFMediaType* curType = nullptr;
        UINT32 curW = want.width, curH = want.height;
        GUID curSub = MFVideoFormat_NV12;
        if (SUCCEEDED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &curType)) && curType) {
            MFGetAttributeSize(curType, MF_MT_FRAME_SIZE, &curW, &curH);
            curType->GetGUID(MF_MT_SUBTYPE, &curSub);
            curType->Release();
        }

        std::vector<uint8_t> localRgb(static_cast<size_t>(curW) * curH * 4);
        ULONGLONG fpsWindowStart = GetTickCount64();
        int fpsFrames = 0;

        while (g_previewRunning.load(std::memory_order_acquire) &&
               g_modeSwitchGen.load(std::memory_order_acquire) == myGen) {
            DWORD si = 0, fl = 0; LONGLONG ts = 0; IMFSample* sample = nullptr;
            if (FAILED(reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &si, &fl, &ts, &sample))) {
                SetStatus(g_str->streamLost);
                break;
            }
            if (fl & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                if (SUCCEEDED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &curType)) && curType) {
                    MFGetAttributeSize(curType, MF_MT_FRAME_SIZE, &curW, &curH);
                    curType->GetGUID(MF_MT_SUBTYPE, &curSub);
                    curType->Release();
                    localRgb.resize(static_cast<size_t>(curW) * curH * 4);
                }
            }
            if (sample) {
                IMFMediaBuffer* buf = nullptr;
                if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && buf) {
                    BYTE* p = nullptr; DWORD len = 0;
                    if (SUCCEEDED(buf->Lock(&p, nullptr, &len))) {
                        if (IsEqualGUID(curSub, MFVideoFormat_NV12) && len >= curW * curH * 3 / 2)
                            Nv12ToBgr32(p, localRgb.data(), static_cast<int>(curW), static_cast<int>(curH));
                        else if (IsEqualGUID(curSub, MFVideoFormat_YUY2) && len >= curW * curH * 2)
                            Yuy2ToBgr32(p, localRgb.data(), static_cast<int>(curW), static_cast<int>(curH));
                        buf->Unlock();
                        {
                            std::lock_guard<std::mutex> lk(g_frameMutex);
                            g_rgbFrame.assign(localRgb.begin(), localRgb.end());
                            g_frameW = static_cast<int>(curW);
                            g_frameH = static_cast<int>(curH);
                        }
                        if (g_hwnd) PostMessageW(g_hwnd, WM_APP_NEW_FRAME, 0, 0);
                        ++fpsFrames;
                        ULONGLONG now = GetTickCount64();
                        if (now - fpsWindowStart >= 500) {
                            double measured = (fpsFrames * 1000.0) / static_cast<double>(now - fpsWindowStart);
                            wchar_t st[180];
                            swprintf_s(st, g_str->liveStatusFmt, curW, curH, measured);
                            SetStatus(st);
                            fpsWindowStart = now;
                            fpsFrames = 0;
                        }
                    }
                    buf->Release();
                }
                sample->Release();
            }
        }

        reader->Release();
        src->Shutdown();
        src->Release();
        if (g_previewRunning.load(std::memory_order_acquire) &&
            g_modeSwitchGen.load(std::memory_order_acquire) != myGen) {
            SetStatus(g_str->switchingMode);
            Sleep(120);
        }
    }

    MFShutdown();
    CoUninitialize();
}

void PopulateFpsCombo(bool isQvga, uint32_t selectFps) {
    SendMessageW(g_cmbFps, CB_RESETCONTENT, 0, 0);
    const uint32_t* list = isQvga ? kQvgaFps : kVgaFps;
    const size_t count = isQvga ? (sizeof(kQvgaFps) / sizeof(kQvgaFps[0])) : (sizeof(kVgaFps) / sizeof(kVgaFps[0]));
    int selIdx = 0;
    for (size_t i = 0; i < count; ++i) {
        wchar_t buf[32]; swprintf_s(buf, L"%u FPS", list[i]);
        LRESULT idx = SendMessageW(g_cmbFps, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(buf));
        SendMessageW(g_cmbFps, CB_SETITEMDATA, static_cast<WPARAM>(idx), static_cast<LPARAM>(list[i]));
        if (list[i] == selectFps) selIdx = static_cast<int>(idx);
    }
    SendMessageW(g_cmbFps, CB_SETCURSEL, static_cast<WPARAM>(selIdx), 0);
    g_mode.fps = static_cast<uint32_t>(SendMessageW(g_cmbFps, CB_GETITEMDATA, static_cast<WPARAM>(selIdx), 0));
}

void ApplyLangTexts() {
    g_str = &GetSettingsStrings(g_lang);
    std::wstring title = std::wstring(g_str->winTitle) + L" (Portable)";
    SetWindowTextW(g_hwnd, title.c_str());
    SetWindowTextW(g_lblHeader, g_str->header);
    SetWindowTextW(g_btnLang, g_lang == AppLang::Turkish ? L"EN" : L"TR");
    SetWindowTextW(g_lblRes, g_str->resolution);
    SetWindowTextW(g_lblFps, g_str->fps);
    SetWindowTextW(g_lblAutoGain, g_str->autoGainExp);
    SetWindowTextW(g_lblGain, g_str->gain);
    SetWindowTextW(g_lblExp, g_str->exposure);
    SetWindowTextW(g_lblAwb, g_str->autoWhiteBalance);
    SetWindowTextW(g_lblRed, g_str->red);
    SetWindowTextW(g_lblGreen, g_str->green);
    SetWindowTextW(g_lblBlue, g_str->blue);
    SetWindowTextW(g_lblFlipH, g_str->flipH);
    SetWindowTextW(g_lblFlipV, g_str->flipV);
    SetWindowTextW(g_btnReset, g_str->resetBtn);
}

void SyncControlsFromSettings() {
    g_updatingUi = true;
    const bool isQvga = (g_mode.width == 320 && g_mode.height == 240);
    SendMessageW(g_cmbRes, CB_SETCURSEL, isQvga ? 1 : 0, 0);
    PopulateFpsCombo(isQvga, g_mode.fps);

    SendMessageW(g_chkAutoGain, BM_SETCHECK, g_settings.autoGain ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_sldGain, TBM_SETPOS, TRUE, g_settings.gain);
    SendMessageW(g_sldExp, TBM_SETPOS, TRUE, g_settings.exposure);
    SendMessageW(g_chkAwb, BM_SETCHECK, g_settings.autoWhiteBalance ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_sldRed, TBM_SETPOS, TRUE, g_settings.redBalance);
    SendMessageW(g_sldGreen, TBM_SETPOS, TRUE, g_settings.greenBalance);
    SendMessageW(g_sldBlue, TBM_SETPOS, TRUE, g_settings.blueBalance);
    SendMessageW(g_chkFlipH, BM_SETCHECK, g_settings.flipH ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_chkFlipV, BM_SETCHECK, g_settings.flipV ? BST_CHECKED : BST_UNCHECKED, 0);

    wchar_t num[16];
    swprintf_s(num, L"%u", g_settings.gain); SetWindowTextW(g_lblGainVal, num);
    swprintf_s(num, L"%u", g_settings.exposure); SetWindowTextW(g_lblExpVal, num);
    swprintf_s(num, L"%u", g_settings.redBalance); SetWindowTextW(g_lblRedVal, num);
    swprintf_s(num, L"%u", g_settings.greenBalance); SetWindowTextW(g_lblGreenVal, num);
    swprintf_s(num, L"%u", g_settings.blueBalance); SetWindowTextW(g_lblBlueVal, num);

    const BOOL manualExp = g_settings.autoGain ? FALSE : TRUE;
    EnableWindow(g_sldGain, manualExp); EnableWindow(g_sldExp, manualExp);
    const BOOL manualWb = g_settings.autoWhiteBalance ? FALSE : TRUE;
    EnableWindow(g_sldRed, manualWb); EnableWindow(g_sldGreen, manualWb); EnableWindow(g_sldBlue, manualWb);
    g_updatingUi = false;
}

void ReadSlidersAndSave() {
    if (g_updatingUi) return;
    g_settings.autoGain         = SendMessageW(g_chkAutoGain, BM_GETCHECK, 0, 0) == BST_CHECKED;
    g_settings.gain             = static_cast<uint8_t>(SendMessageW(g_sldGain, TBM_GETPOS, 0, 0));
    g_settings.exposure         = static_cast<uint8_t>(SendMessageW(g_sldExp, TBM_GETPOS, 0, 0));
    g_settings.autoWhiteBalance = SendMessageW(g_chkAwb, BM_GETCHECK, 0, 0) == BST_CHECKED;
    g_settings.redBalance       = static_cast<uint8_t>(SendMessageW(g_sldRed, TBM_GETPOS, 0, 0));
    g_settings.greenBalance     = static_cast<uint8_t>(SendMessageW(g_sldGreen, TBM_GETPOS, 0, 0));
    g_settings.blueBalance      = static_cast<uint8_t>(SendMessageW(g_sldBlue, TBM_GETPOS, 0, 0));
    g_settings.flipH            = SendMessageW(g_chkFlipH, BM_GETCHECK, 0, 0) == BST_CHECKED;
    g_settings.flipV            = SendMessageW(g_chkFlipV, BM_GETCHECK, 0, 0) == BST_CHECKED;
    SyncControlsFromSettings();
    SaveAllToRegistry(g_settings, g_mode);
}

void OnModeChanged(bool resChanged) {
    if (g_updatingUi) return;
    g_updatingUi = true;
    const bool isQvga = (SendMessageW(g_cmbRes, CB_GETCURSEL, 0, 0) == 1);
    g_mode.width = isQvga ? 320 : 640;
    g_mode.height = isQvga ? 240 : 480;
    if (resChanged) {
        PopulateFpsCombo(isQvga, isQvga ? 125 : 75);
    } else {
        LRESULT s = SendMessageW(g_cmbFps, CB_GETCURSEL, 0, 0);
        if (s >= 0) g_mode.fps = static_cast<uint32_t>(SendMessageW(g_cmbFps, CB_GETITEMDATA, static_cast<WPARAM>(s), 0));
    }
    g_updatingUi = false;
    SaveAllToRegistry(g_settings, g_mode);
    g_modeSwitchGen.fetch_add(1, std::memory_order_release);
}

HWND MakeLabel(HWND parent, const wchar_t* text, int x, int y, int w, int h, int id = 0, bool bold = false, DWORD extra = 0) {
    HWND hw = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_NOPREFIX | extra,
                              x, y, w, h, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_hInst, nullptr);
    SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(bold ? g_fontBold : g_font), TRUE);
    return hw;
}

HWND MakeCheckBoxOnly(HWND parent, int x, int y, int id) {
    return CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                           x, y, 20, 22, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_hInst, nullptr);
}

HWND MakeSlider(HWND parent, int x, int y, int w, int minV, int maxV, int id) {
    HWND hw = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS,
                              x, y, w, 26, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_hInst, nullptr);
    SendMessageW(hw, TBM_SETRANGE, TRUE, MAKELONG(minV, maxV));
    return hw;
}

HWND MakeCombo(HWND parent, int x, int y, int w, int id) {
    HWND hw = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                              x, y, w, 220, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_hInst, nullptr);
    SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    return hw;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g_hwnd = hwnd;
            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));

            g_bgBrush   = CreateSolidBrush(kBgColor);
            g_cardBrush = CreateSolidBrush(kCardColor);
            g_font      = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            g_fontBold  = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");

            int y = 18;
            g_lblHeader = MakeLabel(hwnd, L"", kPanelX, y, kPanelW - 50, 24, 0, true);
            g_btnLang = CreateWindowExW(0, L"BUTTON", L"EN", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                        kPanelX + kPanelW - 44, y - 2, 44, 24, hwnd,
                                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_BTN_LANG)), g_hInst, nullptr);
            SendMessageW(g_btnLang, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
            y += 32;

            g_lblRes = MakeLabel(hwnd, L"", kPanelX, y, 140, 18);
            g_lblFps = MakeLabel(hwnd, L"", kPanelX + 154, y, 140, 18);
            y += 22;
            g_cmbRes = MakeCombo(hwnd, kPanelX, y, 142, ID_CMB_RES);
            SendMessageW(g_cmbRes, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"640 x 480"));
            SendMessageW(g_cmbRes, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"320 x 240"));
            g_cmbFps = MakeCombo(hwnd, kPanelX + 154, y, 142, ID_CMB_FPS);
            y += 40;

            g_chkAutoGain = MakeCheckBoxOnly(hwnd, kPanelX, y, ID_CHK_AUTOGAIN);
            g_lblAutoGain = MakeLabel(hwnd, L"", kPanelX + 24, y + 1, kPanelW - 24, 20);
            y += 30;

            g_lblGain = MakeLabel(hwnd, L"", kPanelX, y, 220, 20);
            g_lblGainVal = MakeLabel(hwnd, L"20", kPanelX + 240, y, 50, 20, ID_LBL_GAIN_VAL, false, SS_RIGHT);
            y += 22;
            g_sldGain = MakeSlider(hwnd, kPanelX, y, kPanelW, 0, 63, ID_SLD_GAIN);
            y += 34;

            g_lblExp = MakeLabel(hwnd, L"", kPanelX, y, 220, 20);
            g_lblExpVal = MakeLabel(hwnd, L"120", kPanelX + 240, y, 50, 20, ID_LBL_EXP_VAL, false, SS_RIGHT);
            y += 22;
            g_sldExp = MakeSlider(hwnd, kPanelX, y, kPanelW, 0, 255, ID_SLD_EXPOSURE);
            y += 38;

            g_chkAwb = MakeCheckBoxOnly(hwnd, kPanelX, y, ID_CHK_AWB);
            g_lblAwb = MakeLabel(hwnd, L"", kPanelX + 24, y + 1, kPanelW - 24, 20);
            y += 30;

            g_lblRed = MakeLabel(hwnd, L"", kPanelX, y, 220, 20);
            g_lblRedVal = MakeLabel(hwnd, L"128", kPanelX + 240, y, 50, 20, ID_LBL_RED_VAL, false, SS_RIGHT);
            y += 22;
            g_sldRed = MakeSlider(hwnd, kPanelX, y, kPanelW, 0, 255, ID_SLD_RED);
            y += 30;

            g_lblGreen = MakeLabel(hwnd, L"", kPanelX, y, 220, 20);
            g_lblGreenVal = MakeLabel(hwnd, L"128", kPanelX + 240, y, 50, 20, ID_LBL_GREEN_VAL, false, SS_RIGHT);
            y += 22;
            g_sldGreen = MakeSlider(hwnd, kPanelX, y, kPanelW, 0, 255, ID_SLD_GREEN);
            y += 30;

            g_lblBlue = MakeLabel(hwnd, L"", kPanelX, y, 220, 20);
            g_lblBlueVal = MakeLabel(hwnd, L"128", kPanelX + 240, y, 50, 20, ID_LBL_BLUE_VAL, false, SS_RIGHT);
            y += 22;
            g_sldBlue = MakeSlider(hwnd, kPanelX, y, kPanelW, 0, 255, ID_SLD_BLUE);
            y += 36;

            g_chkFlipH = MakeCheckBoxOnly(hwnd, kPanelX, y, ID_CHK_FLIPH);
            g_lblFlipH = MakeLabel(hwnd, L"", kPanelX + 24, y + 1, 118, 20);
            g_chkFlipV = MakeCheckBoxOnly(hwnd, kPanelX + 150, y, ID_CHK_FLIPV);
            g_lblFlipV = MakeLabel(hwnd, L"", kPanelX + 174, y + 1, 118, 20);
            y += 36;

            g_btnReset = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                         kPanelX, y, kPanelW, 34, hwnd,
                                         reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_BTN_RESET)), g_hInst, nullptr);
            SendMessageW(g_btnReset, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);

            ApplyLangTexts();
            wcsncpy_s(g_statusText, g_str->connecting, _TRUNCATE);
            g_lblStatus = MakeLabel(hwnd, g_statusText, kPreviewX, kPreviewY + kPreviewH + 14, kPreviewW, 24, ID_LBL_STATUS);

            g_settings = LoadPersistedSettings();
            g_mode     = LoadPreferredMode();
            SyncControlsFromSettings();

            g_previewRunning.store(true, std::memory_order_release);
            g_previewThread = std::thread(PreviewThreadProc);
            return 0;
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            HWND ctl = reinterpret_cast<HWND>(lp);
            SetTextColor(hdc, ctl == g_lblStatus ? kMutedText : kTextColor);
            SetBkColor(hdc, kBgColor);
            return reinterpret_cast<LRESULT>(g_bgBrush);
        }

        case WM_ERASEBKGND: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            RECT rc{}; GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, g_bgBrush);
            return 1;
        }

        case WM_COMMAND: {
            const int id = LOWORD(wp);
            const int code = HIWORD(wp);
            if (id == ID_BTN_LANG) {
                g_lang = (g_lang == AppLang::Turkish) ? AppLang::English : AppLang::Turkish;
                ApplyLangTexts();
            } else if (id == ID_CMB_RES && code == CBN_SELCHANGE) {
                OnModeChanged(true);
            } else if (id == ID_CMB_FPS && code == CBN_SELCHANGE) {
                OnModeChanged(false);
            } else if (id == ID_BTN_RESET) {
                g_settings = Ps3EyeSettings{};
                g_mode     = PreferredMode{};
                SyncControlsFromSettings();
                SaveAllToRegistry(g_settings, g_mode);
                g_modeSwitchGen.fetch_add(1, std::memory_order_release);
            } else if (id == ID_CHK_AUTOGAIN || id == ID_CHK_AWB || id == ID_CHK_FLIPH || id == ID_CHK_FLIPV) {
                ReadSlidersAndSave();
            }
            return 0;
        }

        case WM_HSCROLL:
            ReadSlidersAndSave();
            return 0;

        case WM_APP_NEW_FRAME: {
            RECT r{ kPreviewX, kPreviewY, kPreviewX + kPreviewW, kPreviewY + kPreviewH };
            InvalidateRect(hwnd, &r, FALSE);
            return 0;
        }

        case WM_APP_STATUS: {
            std::lock_guard<std::mutex> lk(g_frameMutex);
            SetWindowTextW(g_lblStatus, g_statusText);
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT frameRc{ kPreviewX, kPreviewY, kPreviewX + kPreviewW, kPreviewY + kPreviewH };
            std::lock_guard<std::mutex> lk(g_frameMutex);
            if (!g_rgbFrame.empty() && g_frameW > 0 && g_frameH > 0) {
                BITMAPINFO bmi{};
                bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
                bmi.bmiHeader.biWidth       = g_frameW;
                bmi.bmiHeader.biHeight      = -g_frameH;
                bmi.bmiHeader.biPlanes      = 1;
                bmi.bmiHeader.biBitCount    = 32;
                bmi.bmiHeader.biCompression = BI_RGB;
                SetStretchBltMode(hdc, HALFTONE);
                StretchDIBits(hdc, kPreviewX, kPreviewY, kPreviewW, kPreviewH,
                              0, 0, g_frameW, g_frameH, g_rgbFrame.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
            } else {
                FillRect(hdc, &frameRc, g_cardBrush);
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, kMutedText);
                SelectObject(hdc, g_font);
                DrawTextW(hdc, g_str->connecting, -1, &frameRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_DESTROY: {
            g_previewRunning.store(false, std::memory_order_release);
            if (g_previewThread.joinable()) g_previewThread.join();
            StopPortableSession();
            if (g_bgBrush) DeleteObject(g_bgBrush);
            if (g_cardBrush) DeleteObject(g_cardBrush);
            if (g_font) DeleteObject(g_font);
            if (g_fontBold) DeleteObject(g_fontBold);
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nCmdShow) {
    g_hInst = hInst;
    g_lang = DetectSystemDefaultLang();
    g_str  = &GetSettingsStrings(g_lang);

    StartPortableSession();

    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInst;
    wc.hIcon         = LoadIconW(hInst, MAKEINTRESOURCEW(kResIcon));
    wc.hIconSm       = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(kResIcon), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(kBgColor);
    wc.lpszClassName = L"PS3EyePortableWindow";
    RegisterClassExW(&wc);

    RECT rc{ 0, 0, kWinW, kWinH };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    AdjustWindowRect(&rc, style, FALSE);

    std::wstring title = std::wstring(g_str->winTitle) + L" (Portable)";
    HWND hwnd = CreateWindowExW(
        0, wc.lpszClassName, title.c_str(),
        style, CW_USEDEFAULT, CW_USEDEFAULT,
        rc.right - rc.left, rc.bottom - rc.top,
        nullptr, nullptr, hInst, nullptr);

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
