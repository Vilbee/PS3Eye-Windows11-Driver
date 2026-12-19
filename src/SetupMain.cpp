#include "Common.h"
#include "Localization.h"
#include "Ps3EyeWinUsb.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <shellapi.h>
#include <wincrypt.h>
#include <mssip.h>
#include <mscat.h>
#include <aclapi.h>
#include <sddl.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>

using namespace ps3vcam;

namespace {

constexpr int kWinW = 540;
constexpr int kWinH = 345;

constexpr int kResAppIcon      = 101;
constexpr int RES_VCAM_DLL     = 201;
constexpr int RES_SETTINGS_EXE = 202;
constexpr int RES_CTL_EXE      = 203;
constexpr int RES_WINUSB_INF   = 204;

constexpr const wchar_t* kInstallDir   = L"C:\\Program Files\\PS3EyeOnDemand";
constexpr const wchar_t* kDriverDir    = L"C:\\Program Files\\PS3EyeOnDemand\\driver";
constexpr const wchar_t* kProgramData  = L"C:\\ProgramData\\PS3EyeOnDemand";
constexpr const wchar_t* kUninstallKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PS3EyeOnDemand";
constexpr const wchar_t* kStartMenuLnk = L"C:\\ProgramData\\Microsoft\\Windows\\Start Menu\\Programs\\PS3 Eye Camera.lnk";

constexpr UINT WM_APP_LOG      = WM_APP + 10;
constexpr UINT WM_APP_PROGRESS = WM_APP + 11;
constexpr UINT WM_APP_DONE     = WM_APP + 12;

enum ControlId {
    ID_RAD_TR = 2001,
    ID_RAD_EN,
    ID_LBL_TR,
    ID_LBL_EN,
    ID_BTN_INSTALL,
    ID_BTN_UNINSTALL,
    ID_BTN_CLOSE,
    ID_PROGRESS,
    ID_LOG,
};

constexpr COLORREF kBgColor   = RGB(26, 26, 30);
constexpr COLORREF kCardColor = RGB(36, 36, 42);
constexpr COLORREF kTextColor = RGB(236, 236, 240);

HINSTANCE g_hInst = nullptr;
HWND g_hwnd = nullptr;
HICON g_logoIcon = nullptr;
HBRUSH g_bgBrush = nullptr;
HBRUSH g_cardBrush = nullptr;
HFONT g_font = nullptr;
HFONT g_fontTitle = nullptr;
HFONT g_fontBold = nullptr;
HFONT g_fontMono = nullptr;

HWND g_lblLang = nullptr, g_lblStatus = nullptr;
HWND g_radTr = nullptr, g_radEn = nullptr;
HWND g_btnInstall = nullptr, g_btnUninstall = nullptr, g_btnClose = nullptr;
HWND g_progress = nullptr, g_logEdit = nullptr;

AppLang g_lang = AppLang::Turkish;
bool g_autoUninstallArg = false;
bool g_launchOnClose = false;
bool g_alreadyInstalled = false;
bool g_finished = false;

bool CheckAlreadyInstalled() {
    std::wstring dll = std::wstring(kInstallDir) + L"\\PS3EyeVCam.dll";
    if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES)
        return false;
    wchar_t keyPath[128]{};
    swprintf_s(keyPath, L"Software\\Classes\\CLSID\\%s", kVCamClsidString);
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, keyPath, 0, KEY_READ, &k) != ERROR_SUCCESS)
        return false;
    RegCloseKey(k);
    return true;
}
std::atomic<bool> g_busy{ false };
std::thread g_worker;

std::mutex g_logMutex;
std::wstring g_pendingLog;

// ---- mssign32 SignerSign declarations ----
struct SIGNER_FILE_INFO_M { DWORD cbSize; LPCWSTR pwszFileName; HANDLE hFile; };
struct SIGNER_SUBJECT_INFO_M { DWORD cbSize; DWORD* pdwIndex; DWORD dwSubjectChoice; union { SIGNER_FILE_INFO_M* pSignerFileInfo; void* pBlob; }; };
struct SIGNER_CERT_STORE_INFO_M { DWORD cbSize; PCCERT_CONTEXT pSigningCert; DWORD dwCertPolicy; HCERTSTORE hCertStore; };
struct SIGNER_CERT_M { DWORD cbSize; DWORD dwCertChoice; union { LPCWSTR pwszSpcFile; SIGNER_CERT_STORE_INFO_M* pCertStoreInfo; void* pSpcChainInfo; }; HWND hwnd; };
struct SIGNER_SIGNATURE_INFO_M { DWORD cbSize; ALG_ID algidHash; DWORD dwAttrChoice; union { void* pAttrAuthcode; }; PCRYPT_ATTRIBUTES psAuthenticated; PCRYPT_ATTRIBUTES psUnauthenticated; };
typedef HRESULT(WINAPI* PFN_SignerSign)(SIGNER_SUBJECT_INFO_M*, SIGNER_CERT_M*, SIGNER_SIGNATURE_INFO_M*, void*, LPCWSTR, LPCWSTR, LPVOID);

void AppendLog(const std::wstring& line) {
    {
        std::lock_guard<std::mutex> lk(g_logMutex);
        g_pendingLog += line + L"\r\n";
    }
    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_LOG, 0, 0);
}

void SetProgress(int pct, const wchar_t* status = nullptr) {
    if (status) AppendLog(status);
    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_PROGRESS, static_cast<WPARAM>(pct), 0);
}

bool ExtractResourceToFile(int resId, const std::wstring& dstPath) {
    HRSRC hRes = FindResourceW(g_hInst, MAKEINTRESOURCEW(resId), RT_RCDATA);
    if (!hRes) return false;
    HGLOBAL hMem = LoadResource(g_hInst, hRes);
    if (!hMem) return false;
    DWORD sz = SizeofResource(g_hInst, hRes);
    const void* data = LockResource(hMem);
    if (!data || sz == 0) return false;

    HANDLE hf = CreateFileW(dstPath.c_str(), GENERIC_WRITE, 0, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(hf, data, sz, &written, nullptr);
    CloseHandle(hf);
    return ok && written == sz;
}

void KillProcessByName(const wchar_t* exeName) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, exeName) == 0) {
                HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
                if (hp) {
                    TerminateProcess(hp, 0);
                    WaitForSingleObject(hp, 2000);
                    CloseHandle(hp);
                }
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
}

DWORD RunHiddenProcess(const std::wstring& cmdLine, std::wstring* capturedOut = nullptr) {
    SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
    HANDLE hRead = nullptr, hWrite = nullptr;
    if (capturedOut) {
        CreatePipe(&hRead, &hWrite, &sa, 0);
        SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW | (capturedOut ? STARTF_USESTDHANDLES : 0);
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError  = hWrite;

    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');

    DWORD exitCode = 1;
    if (CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, capturedOut ? TRUE : FALSE,
                       CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        if (hWrite) { CloseHandle(hWrite); hWrite = nullptr; }
        if (capturedOut && hRead) {
            std::string raw;
            char buf[512];
            DWORD n = 0;
            while (ReadFile(hRead, buf, sizeof(buf), &n, nullptr) && n > 0)
                raw.append(buf, n);
            int wn = MultiByteToWideChar(CP_OEMCP, 0, raw.c_str(), static_cast<int>(raw.size()), nullptr, 0);
            if (wn > 0) {
                capturedOut->resize(wn);
                MultiByteToWideChar(CP_OEMCP, 0, raw.c_str(), static_cast<int>(raw.size()), capturedOut->data(), wn);
            }
        }
        WaitForSingleObject(pi.hProcess, 60000);
        GetExitCodeProcess(pi.hProcess, &exitCode);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (hWrite) CloseHandle(hWrite);
    if (hRead) CloseHandle(hRead);
    return exitCode;
}

void ControlFrameServer(bool start) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return;
    SC_HANDLE svc = OpenServiceW(scm, L"FrameServer", SERVICE_START | SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (svc) {
        SERVICE_STATUS ss{};
        if (start) {
            StartServiceW(svc, 0, nullptr);
            Sleep(400);
        } else {
            ControlService(svc, SERVICE_CONTROL_STOP, &ss);
            for (int i = 0; i < 20; ++i) {
                if (QueryServiceStatus(svc, &ss) && ss.dwCurrentState == SERVICE_STOPPED)
                    break;
                Sleep(150);
            }
        }
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

bool CreateAndInstallSelfSignedWinUsbDriver(const std::wstring& infPath, const std::wstring& catPath) {
    // 1. Build SHA-256 catalog containing ps3eye_winusb.inf
    HANDLE hCat = CryptCATOpen(const_cast<LPWSTR>(catPath.c_str()),
                               CRYPTCAT_OPEN_CREATENEW, 0, CRYPTCAT_VERSION_2, 0);
    if (hCat == INVALID_HANDLE_VALUE) {
        AppendLog(L"[WARN] CryptCATOpen failed");
        return false;
    }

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
    if (!CryptSIPRetrieveSubjectGuidForCatalogFile(infPath.c_str(), nullptr, &sipGuid)) {
        CryptCATClose(hCat);
        return false;
    }
    SIP_DISPATCH_INFO sip{};
    sip.cbSize = sizeof(sip);
    if (!CryptSIPLoad(&sipGuid, 0, &sip)) {
        CryptCATClose(hCat);
        return false;
    }

    SIP_SUBJECTINFO subj{};
    subj.cbSize = sizeof(subj);
    subj.pgSubjectType = &sipGuid;
    subj.pwsFileName = infPath.c_str();
    subj.pwsDisplayName = L"ps3eye_winusb.inf";
    subj.DigestAlgorithm.pszObjId = const_cast<LPSTR>(szOID_NIST_sha256);
    subj.dwFlags = SPC_INC_PE_RESOURCES_FLAG | SPC_INC_PE_IMPORT_ADDR_TABLE_FLAG | MSSIP_FLAGS_PROHIBIT_RESIZE_ON_CREATE;

    DWORD cbIndirect = 0;
    sip.pfCreate(&subj, &cbIndirect, nullptr);
    std::vector<BYTE> indBuf(cbIndirect);
    auto* ind = reinterpret_cast<SIP_INDIRECT_DATA*>(indBuf.data());
    if (!sip.pfCreate(&subj, &cbIndirect, ind)) {
        CryptCATClose(hCat);
        return false;
    }

    wchar_t tag[128]{};
    for (DWORD i = 0; i < ind->Digest.cbData && i < 60; ++i)
        swprintf_s(tag + i * 2, 3, L"%02X", ind->Digest.pbData[i]);

    CRYPTCATMEMBER* mem = CryptCATPutMemberInfo(hCat, const_cast<LPWSTR>(infPath.c_str()),
                                                tag, &sipGuid, 0x200, cbIndirect, indBuf.data());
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
    BOOL persisted = CryptCATPersistStore(hCat);
    CryptCATClose(hCat);
    if (!persisted) return false;

    // 2. Generate ephemeral self-signed code-signing cert, sign .cat, trust in LocalMachine stores
    const wchar_t* kKeyName = L"PS3EyeOnDemandWinUsbKey";
    HCRYPTPROV hProv = 0;
    HCRYPTKEY hKey = 0;
    CryptAcquireContextW(&hProv, kKeyName, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET);
    if (!CryptAcquireContextW(&hProv, kKeyName, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET))
        return false;
    if (!CryptGenKey(hProv, AT_SIGNATURE, (2048 << 16) | CRYPT_EXPORTABLE, &hKey)) {
        CryptReleaseContext(hProv, 0);
        return false;
    }

    BYTE nameBlob[256];
    DWORD cbName = sizeof(nameBlob);
    CertStrToNameW(X509_ASN_ENCODING, L"CN=PS3 Eye Camera WinUSB Driver (Mahmut)",
                   CERT_X500_NAME_STR, nullptr, nameBlob, &cbName, nullptr);
    CERT_NAME_BLOB subjName{ cbName, nameBlob };
    CRYPT_KEY_PROV_INFO kpi{};
    kpi.pwszContainerName = const_cast<LPWSTR>(kKeyName);
    kpi.pwszProvName      = const_cast<LPWSTR>(MS_ENH_RSA_AES_PROV_W);
    kpi.dwProvType        = PROV_RSA_AES;
    kpi.dwKeySpec         = AT_SIGNATURE;
    CRYPT_ALGORITHM_IDENTIFIER sigAlg{};
    sigAlg.pszObjId = const_cast<LPSTR>(szOID_RSA_SHA256RSA);

    LPSTR ekuOid = const_cast<LPSTR>(szOID_PKIX_KP_CODE_SIGNING);
    CERT_ENHKEY_USAGE eku{ 1, &ekuOid };
    BYTE ekuBuf[128];
    DWORD cbEku = sizeof(ekuBuf);
    CryptEncodeObject(X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, &eku, ekuBuf, &cbEku);
    CERT_EXTENSION ext{};
    ext.pszObjId = const_cast<LPSTR>(szOID_ENHANCED_KEY_USAGE);
    ext.fCritical = FALSE;
    ext.Value = { cbEku, ekuBuf };
    CERT_EXTENSIONS exts{ 1, &ext };

    SYSTEMTIME stStart{}, stEnd{};
    GetSystemTime(&stStart);
    stEnd = stStart;
    stEnd.wYear += 20;

    PCCERT_CONTEXT cert = CertCreateSelfSignCertificate(hProv, &subjName, 0, &kpi, &sigAlg, &stStart, &stEnd, &exts);
    bool ok = false;
    if (cert) {
        // Install public cert into LocalMachine\Root and LocalMachine\TrustedPublisher
        for (const wchar_t* storeName : { L"Root", L"TrustedPublisher" }) {
            HCERTSTORE st = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                                          CERT_SYSTEM_STORE_LOCAL_MACHINE, storeName);
            if (st) {
                CertAddCertificateContextToStore(st, cert, CERT_STORE_ADD_REPLACE_EXISTING, nullptr);
                CertCloseStore(st, 0);
            }
        }

        // Sign catalog
        HMODULE hMs = LoadLibraryW(L"mssign32.dll");
        auto pSign = hMs ? reinterpret_cast<PFN_SignerSign>(GetProcAddress(hMs, "SignerSign")) : nullptr;
        if (pSign) {
            DWORD idx = 0;
            SIGNER_FILE_INFO_M fi{ sizeof(fi), catPath.c_str(), nullptr };
            SIGNER_SUBJECT_INFO_M si{ sizeof(si), &idx, 1, { &fi } };
            SIGNER_CERT_STORE_INFO_M csi{ sizeof(csi), cert, 2, nullptr };
            SIGNER_CERT_M sc{ sizeof(sc), 2, {}, nullptr };
            sc.pCertStoreInfo = &csi;
            SIGNER_SIGNATURE_INFO_M sgi{ sizeof(sgi), CALG_SHA_256, 0, { nullptr }, nullptr, nullptr };
            ok = SUCCEEDED(pSign(&si, &sc, &sgi, nullptr, nullptr, nullptr, nullptr));
        }
        if (hMs) FreeLibrary(hMs);
        CertFreeCertificateContext(cert);
    }

    // Destroy private key immediately so it never lingers on disk!
    CryptDestroyKey(hKey);
    CryptReleaseContext(hProv, 0);
    CryptAcquireContextW(&hProv, kKeyName, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET);

    if (!ok) return false;

    wchar_t sysDir[MAX_PATH]{};
    GetSystemDirectoryW(sysDir, MAX_PATH);
    std::wstring cmd = std::wstring(L"\"") + sysDir + L"\\pnputil.exe\" /add-driver \"" + infPath + L"\" /install";
    std::wstring out;
    DWORD rc = RunHiddenProcess(cmd, &out);
    AppendLog(L"pnputil exit=" + std::to_wstring(rc));
    return (rc == 0 || rc == 259 || rc == 3010);
}

std::wstring GetDesktopShortcutPath() {
    wchar_t desk[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_DESKTOPDIRECTORY, nullptr, 0, desk)))
        return std::wstring(desk) + L"\\PS3 Eye Camera.lnk";
    return L"C:\\Users\\Public\\Desktop\\PS3 Eye Camera.lnk";
}

bool CreateShortcutAt(const wchar_t* lnkPath, const wchar_t* targetExe, const wchar_t* workDir, const wchar_t* desc) {
    IShellLinkW* link = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
    bool ok = false;
    if (SUCCEEDED(hr) && link) {
        link->SetPath(targetExe);
        link->SetWorkingDirectory(workDir);
        link->SetDescription(desc);
        link->SetIconLocation(targetExe, 0);
        IPersistFile* pf = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&pf))) && pf) {
            ok = SUCCEEDED(pf->Save(lnkPath, TRUE));
            pf->Release();
        }
        link->Release();
    }
    return ok;
}

bool CreateAppShortcuts(const wchar_t* targetExe, const wchar_t* workDir, const wchar_t* desc) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool ok1 = CreateShortcutAt(kStartMenuLnk, targetExe, workDir, desc);
    bool ok2 = CreateShortcutAt(GetDesktopShortcutPath().c_str(), targetExe, workDir, desc);
    CoUninitialize();
    return ok1 && ok2;
}

void WriteUninstallRegistry(AppLang lang) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, 0, nullptr, 0,
                        KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;

    auto setStr = [&](const wchar_t* name, const std::wstring& val) {
        RegSetValueExW(key, name, 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(val.c_str()),
                       static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
    };
    auto setDw = [&](const wchar_t* name, DWORD val) {
        RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
    };

    std::wstring setupExe = std::wstring(kInstallDir) + L"\\PS3EyeCamera-Setup.exe";
    std::wstring guiExe   = std::wstring(kInstallDir) + L"\\PS3EyeSettings.exe";

    setStr(L"DisplayName", L"PS3 Eye Camera");
    setStr(L"DisplayVersion", L"1.0.0");
    setStr(L"Publisher", L"Mahmut");
    setStr(L"InstallLocation", kInstallDir);
    setStr(L"DisplayIcon", guiExe + L",0");
    setStr(L"UninstallString", L"\"" + setupExe + L"\" --uninstall");
    setDw(L"NoModify", 1);
    setDw(L"NoRepair", 1);
    setDw(L"EstimatedSize", 3200);
    RegCloseKey(key);

    // Save chosen UI language in HKLM\SOFTWARE\PS3EyeOnDemand\Language
    HKEY sk = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kSettingsRegPath, 0, nullptr, 0,
                        KEY_WRITE, nullptr, &sk, nullptr) == ERROR_SUCCESS) {
        const wchar_t* code = (lang == AppLang::Turkish) ? L"tr" : L"en";
        RegSetValueExW(sk, L"Language", 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(code),
                       static_cast<DWORD>((wcslen(code) + 1) * sizeof(wchar_t)));
        RegCloseKey(sk);
    }
}

void RunInstallWorker(AppLang lang) {
    const auto& s = GetSetupStrings(lang);
    int resultCode = 0;

    SetProgress(10, s.stepExtract);
    KillProcessByName(L"PS3EyeSettings.exe");
    ControlFrameServer(false);

    CreateDirectoryW(kInstallDir, nullptr);
    CreateDirectoryW(kDriverDir, nullptr);
    CreateDirectoryW(kProgramData, nullptr);

    std::wstring dllPath = std::wstring(kInstallDir) + L"\\PS3EyeVCam.dll";
    std::wstring guiPath = std::wstring(kInstallDir) + L"\\PS3EyeSettings.exe";
    std::wstring ctlPath = std::wstring(kInstallDir) + L"\\PS3EyeVCamCtl.exe";
    std::wstring infPath = std::wstring(kDriverDir)  + L"\\ps3eye_winusb.inf";
    std::wstring catPath = std::wstring(kDriverDir)  + L"\\ps3eye_winusb.cat";

    if (!ExtractResourceToFile(RES_VCAM_DLL, dllPath) ||
        !ExtractResourceToFile(RES_SETTINGS_EXE, guiPath) ||
        !ExtractResourceToFile(RES_CTL_EXE, ctlPath) ||
        !ExtractResourceToFile(RES_WINUSB_INF, infPath)) {
        AppendLog(L"[ERR] Failed to extract embedded files.");
        ControlFrameServer(true);
        PostMessageW(g_hwnd, WM_APP_DONE, 1, 1);
        return;
    }

    // Copy self into install folder as the official uninstaller
    wchar_t selfPath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, selfPath, MAX_PATH);
    std::wstring dstSetup = std::wstring(kInstallDir) + L"\\PS3EyeCamera-Setup.exe";
    if (_wcsicmp(selfPath, dstSetup.c_str()) != 0)
        CopyFileW(selfPath, dstSetup.c_str(), FALSE);

    SetProgress(35, s.stepWinUsb);
    // If WinUSB is not already bound to PS3 Eye MI_00, generate & install our signed WinUSB driver package
    if (Ps3EyeWinUsb::FindDevicePath().empty()) {
        AppendLog(L"[INFO] WinUSB not yet bound; installing ps3eye_winusb.inf...");
        CreateAndInstallSelfSignedWinUsbDriver(infPath, catPath);
        Sleep(800);
    } else {
        AppendLog(L"[OK] PS3 Eye WinUSB interface detected.");
    }

    SetProgress(65, s.stepRegister);
    ControlFrameServer(true);

    std::wstring ctlOut;
    DWORD rc = RunHiddenProcess(L"\"" + ctlPath + L"\" --install", &ctlOut);
    if (!ctlOut.empty()) AppendLog(ctlOut);
    if (rc != 0) {
        resultCode = static_cast<int>(rc);
    } else {
        // Refresh FrameServer so renamed FriendlyName ("PS3 Eye Camera") takes effect immediately
        ControlFrameServer(false);
        ControlFrameServer(true);

        SetProgress(88, s.stepShortcut);
        WriteUninstallRegistry(lang);
        CreateAppShortcuts(guiPath.c_str(), kInstallDir, s.shortcutDesc);
        SetProgress(100, s.statusDoneInstall);
    }

    PostMessageW(g_hwnd, WM_APP_DONE, 1 /*isInstall*/, static_cast<LPARAM>(resultCode));
}

void RunUninstallWorker(AppLang lang) {
    const auto& s = GetSetupStrings(lang);
    SetProgress(15, s.stepClean);

    KillProcessByName(L"PS3EyeSettings.exe");
    std::wstring ctlPath = std::wstring(kInstallDir) + L"\\PS3EyeVCamCtl.exe";
    if (GetFileAttributesW(ctlPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        std::wstring out;
        RunHiddenProcess(L"\"" + ctlPath + L"\" --uninstall", &out);
        if (!out.empty()) AppendLog(out);
    }

    SetProgress(55, L"FrameServer...");
    ControlFrameServer(false);

    DeleteFileW(kStartMenuLnk);
    DeleteFileW(GetDesktopShortcutPath().c_str());
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kUninstallKey);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kSettingsRegPath);

    DeleteFileW((std::wstring(kInstallDir) + L"\\PS3EyeVCam.dll").c_str());
    DeleteFileW((std::wstring(kInstallDir) + L"\\PS3EyeSettings.exe").c_str());
    DeleteFileW((std::wstring(kInstallDir) + L"\\PS3EyeVCamCtl.exe").c_str());
    DeleteFileW((std::wstring(kProgramData) + L"\\vcam.log").c_str());
    RemoveDirectoryW(kProgramData);

    // Schedule self-deletion on reboot if running from inside kInstallDir
    wchar_t selfPath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, selfPath, MAX_PATH);
    std::wstring dstSetup = std::wstring(kInstallDir) + L"\\PS3EyeCamera-Setup.exe";
    if (_wcsicmp(selfPath, dstSetup.c_str()) == 0) {
        MoveFileExW(dstSetup.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        MoveFileExW(kInstallDir, nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    } else {
        DeleteFileW(dstSetup.c_str());
    }

    ControlFrameServer(true);
    SetProgress(100, s.statusDoneUninstall);
    PostMessageW(g_hwnd, WM_APP_DONE, 0 /*isInstall*/, 0);
}

void ApplyLanguageToUi() {
    const auto& s = GetSetupStrings(g_lang);
    SetWindowTextW(g_hwnd, s.winTitle);
    SetWindowTextW(g_lblLang, s.langGroup);
    SetWindowTextW(g_btnInstall, s.btnInstall);
    SetWindowTextW(g_btnUninstall, s.btnUninstall);
    SetWindowTextW(g_btnClose, s.btnClose);
    if (!g_busy.load() && !g_finished)
        SetWindowTextW(g_lblStatus, g_alreadyInstalled ? s.statusAlreadyInstalled : s.statusReady);
}

HWND MakeLbl(HWND parent, const wchar_t* text, int x, int y, int w, int h, HFONT font, int id = 0, DWORD extra = 0) {
    HWND hw = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_NOPREFIX | extra,
                              x, y, w, h, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_hInst, nullptr);
    SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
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
            g_fontBold  = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            g_fontTitle = CreateFontW(-22, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            g_fontMono  = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Consolas");
            g_logoIcon  = static_cast<HICON>(LoadImageW(g_hInst, MAKEINTRESOURCEW(kResAppIcon),
                                                        IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR));

            // Header with logo + title
            HWND pic = CreateWindowExW(0, L"STATIC", nullptr, WS_CHILD | WS_VISIBLE | SS_ICON,
                                       22, 16, 48, 48, hwnd, nullptr, g_hInst, nullptr);
            SendMessageW(pic, STM_SETICON, reinterpret_cast<WPARAM>(g_logoIcon), 0);

            MakeLbl(hwnd, L"PS3 Eye Camera", 84, 26, 420, 30, g_fontTitle);

            // Language picker (modern blue radio dot + crisp bright white label)
            g_lblLang = MakeLbl(hwnd, L"", 24, 80, 220, 22, g_fontBold);
            g_radTr = CreateWindowExW(0, L"BUTTON", L"",
                                      WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP,
                                      252, 80, 20, 22, hwnd, reinterpret_cast<HMENU>(ID_RAD_TR), g_hInst, nullptr);
            MakeLbl(hwnd, L"Türkçe", 274, 81, 80, 22, g_font, ID_LBL_TR, SS_NOTIFY);

            g_radEn = CreateWindowExW(0, L"BUTTON", L"",
                                      WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
                                      366, 80, 20, 22, hwnd, reinterpret_cast<HMENU>(ID_RAD_EN), g_hInst, nullptr);
            MakeLbl(hwnd, L"English", 388, 81, 80, 22, g_font, ID_LBL_EN, SS_NOTIFY);

            SendMessageW(g_lang == AppLang::Turkish ? g_radTr : g_radEn, BM_SETCHECK, BST_CHECKED, 0);

            // Progress bar & live log
            g_progress = CreateWindowExW(0, PROGRESS_CLASSW, nullptr, WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
                                         24, 118, 492, 18, hwnd, reinterpret_cast<HMENU>(ID_PROGRESS), g_hInst, nullptr);
            SendMessageW(g_progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

            g_logEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                        WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL,
                                        24, 146, 492, 102, hwnd, reinterpret_cast<HMENU>(ID_LOG), g_hInst, nullptr);
            SendMessageW(g_logEdit, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontMono), TRUE);

            g_lblStatus = MakeLbl(hwnd, L"", 24, 256, 492, 34, g_font);

            // Action buttons (show Install if fresh, Uninstall if already installed)
            g_alreadyInstalled = CheckAlreadyInstalled();
            g_btnInstall = CreateWindowExW(0, L"BUTTON", L"",
                                           WS_CHILD | (g_alreadyInstalled ? 0 : WS_VISIBLE) | BS_DEFPUSHBUTTON,
                                           24, 296, 120, 34, hwnd, reinterpret_cast<HMENU>(ID_BTN_INSTALL), g_hInst, nullptr);
            g_btnUninstall = CreateWindowExW(0, L"BUTTON", L"",
                                             WS_CHILD | (g_alreadyInstalled ? WS_VISIBLE : 0) | BS_PUSHBUTTON,
                                             24, 296, 120, 34, hwnd, reinterpret_cast<HMENU>(ID_BTN_UNINSTALL), g_hInst, nullptr);
            g_btnClose = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                         416, 296, 100, 34, hwnd, reinterpret_cast<HMENU>(ID_BTN_CLOSE), g_hInst, nullptr);

            for (HWND b : { g_btnInstall, g_btnUninstall, g_btnClose })
                SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);

            if (g_alreadyInstalled) {
                EnableWindow(g_radTr, FALSE);
                EnableWindow(g_radEn, FALSE);
            }

            ApplyLanguageToUi();

            if (g_autoUninstallArg) {
                PostMessageW(hwnd, WM_COMMAND, MAKEWPARAM(ID_BTN_UNINSTALL, BN_CLICKED), 0);
            }
            return 0;
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, kTextColor);
            SetBkColor(hdc, kBgColor);
            return reinterpret_cast<LRESULT>(g_bgBrush);
        }

        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, kTextColor);
            SetBkColor(hdc, kCardColor);
            return reinterpret_cast<LRESULT>(g_cardBrush);
        }

        case WM_ERASEBKGND: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, g_bgBrush);
            return 1;
        }

        case WM_COMMAND: {
            const int id = LOWORD(wp);
            if ((id == ID_RAD_TR || id == ID_LBL_TR) && !g_busy.load() && !g_alreadyInstalled && !g_finished) {
                g_lang = AppLang::Turkish;
                SendMessageW(g_radTr, BM_SETCHECK, BST_CHECKED, 0);
                SendMessageW(g_radEn, BM_SETCHECK, BST_UNCHECKED, 0);
                ApplyLanguageToUi();
            } else if ((id == ID_RAD_EN || id == ID_LBL_EN) && !g_busy.load() && !g_alreadyInstalled && !g_finished) {
                g_lang = AppLang::English;
                SendMessageW(g_radTr, BM_SETCHECK, BST_UNCHECKED, 0);
                SendMessageW(g_radEn, BM_SETCHECK, BST_CHECKED, 0);
                ApplyLanguageToUi();
            } else if (id == ID_BTN_INSTALL && !g_busy.load() && !g_alreadyInstalled) {
                g_busy.store(true);
                g_launchOnClose = false;
                EnableWindow(g_btnInstall, FALSE);
                EnableWindow(g_btnUninstall, FALSE);
                EnableWindow(g_radTr, FALSE);
                EnableWindow(g_radEn, FALSE);
                SetWindowTextW(g_logEdit, L"");
                SetWindowTextW(g_lblStatus, GetSetupStrings(g_lang).statusInstalling);
                if (g_worker.joinable()) g_worker.join();
                g_worker = std::thread(RunInstallWorker, g_lang);
            } else if (id == ID_BTN_UNINSTALL && !g_busy.load()) {
                const auto& s = GetSetupStrings(g_lang);
                if (MessageBoxW(hwnd, s.uninstallConfirm, s.winTitle, MB_YESNO | MB_ICONQUESTION) == IDYES) {
                    g_busy.store(true);
                    g_launchOnClose = false;
                    EnableWindow(g_btnInstall, FALSE);
                    EnableWindow(g_btnUninstall, FALSE);
                    EnableWindow(g_radTr, FALSE);
                    EnableWindow(g_radEn, FALSE);
                    SetWindowTextW(g_logEdit, L"");
                    SetWindowTextW(g_lblStatus, s.statusUninstalling);
                    if (g_worker.joinable()) g_worker.join();
                    g_worker = std::thread(RunUninstallWorker, g_lang);
                }
            } else if (id == ID_BTN_CLOSE) {
                if (!g_busy.load()) {
                    if (g_launchOnClose) {
                        std::wstring guiPath = std::wstring(kInstallDir) + L"\\PS3EyeSettings.exe";
                        ShellExecuteW(nullptr, L"open", guiPath.c_str(), nullptr, kInstallDir, SW_SHOWNORMAL);
                    }
                    DestroyWindow(hwnd);
                }
            }
            return 0;
        }

        case WM_APP_LOG: {
            std::wstring chunk;
            {
                std::lock_guard<std::mutex> lk(g_logMutex);
                chunk.swap(g_pendingLog);
            }
            if (!chunk.empty()) {
                int len = GetWindowTextLengthW(g_logEdit);
                SendMessageW(g_logEdit, EM_SETSEL, len, len);
                SendMessageW(g_logEdit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(chunk.c_str()));
            }
            return 0;
        }

        case WM_APP_PROGRESS: {
            SendMessageW(g_progress, PBM_SETPOS, wp, 0);
            return 0;
        }

        case WM_APP_DONE: {
            g_busy.store(false);
            const bool isInstall = (wp != 0);
            const int rc = static_cast<int>(lp);
            const auto& s = GetSetupStrings(g_lang);
            if (rc == 0) {
                g_finished = true;
                SetWindowTextW(g_lblStatus, isInstall ? s.statusDoneInstall : s.statusDoneUninstall);
                ShowWindow(g_btnInstall, SW_HIDE);
                ShowWindow(g_btnUninstall, SW_HIDE);
                g_launchOnClose = isInstall;
                SetFocus(g_btnClose);
            } else {
                EnableWindow(g_btnInstall, TRUE);
                EnableWindow(g_btnUninstall, TRUE);
                EnableWindow(g_radTr, TRUE);
                EnableWindow(g_radEn, TRUE);
                wchar_t errBuf[256];
                swprintf_s(errBuf, s.statusFailedFmt, rc);
                SetWindowTextW(g_lblStatus, errBuf);
            }
            return 0;
        }

        case WM_CLOSE: {
            if (g_busy.load()) return 0;
            if (g_launchOnClose) {
                std::wstring guiPath = std::wstring(kInstallDir) + L"\\PS3EyeSettings.exe";
                ShellExecuteW(nullptr, L"open", guiPath.c_str(), nullptr, kInstallDir, SW_SHOWNORMAL);
            }
            DestroyWindow(hwnd);
            return 0;
        }

        case WM_DESTROY: {
            if (g_worker.joinable()) g_worker.join();
            if (g_bgBrush) DeleteObject(g_bgBrush);
            if (g_cardBrush) DeleteObject(g_cardBrush);
            if (g_font) DeleteObject(g_font);
            if (g_fontBold) DeleteObject(g_fontBold);
            if (g_fontTitle) DeleteObject(g_fontTitle);
            if (g_fontMono) DeleteObject(g_fontMono);
            if (g_logoIcon) DestroyIcon(g_logoIcon);
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR cmdLine, int nCmdShow) {
    g_hInst = hInst;
    g_lang = LoadInstalledLanguage();
    if (cmdLine && wcsstr(cmdLine, L"--uninstall"))
        g_autoUninstallArg = true;

    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInst;
    wc.hIcon         = LoadIconW(hInst, MAKEINTRESOURCEW(kResAppIcon));
    wc.hIconSm       = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(kResAppIcon), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(kBgColor);
    wc.lpszClassName = L"PS3EyeCameraSetupWindow";
    RegisterClassExW(&wc);

    RECT rc{ 0, 0, kWinW, kWinH };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    AdjustWindowRect(&rc, style, FALSE);

    HWND hwnd = CreateWindowExW(
        0, wc.lpszClassName, GetSetupStrings(g_lang).winTitle,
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
