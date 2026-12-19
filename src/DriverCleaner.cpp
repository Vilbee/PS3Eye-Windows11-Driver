#include <windows.h>
#include "Localization.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace ps3vcam;

namespace {

struct DriverPkg {
    std::wstring oemName;
    std::wstring origName;
    std::wstring provider;
    std::wstring signer;
};

std::wstring ToLower(std::wstring s) {
    for (auto& c : s) {
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    return s;
}

std::wstring Trim(const std::wstring& s) {
    size_t a = s.find_first_not_of(L" \t\r\n");
    if (a == std::wstring::npos) return {};
    size_t b = s.find_last_not_of(L" \t\r\n");
    return s.substr(a, b - a + 1);
}

DWORD RunPnputil(const std::wstring& args, std::wstring& out) {
    SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
    HANDLE hRead = nullptr, hWrite = nullptr;
    CreatePipe(&hRead, &hWrite, &sa, 0);
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    wchar_t sysDir[MAX_PATH]{};
    GetSystemDirectoryW(sysDir, MAX_PATH);
    std::wstring cmd = std::wstring(L"\"") + sysDir + L"\\pnputil.exe\" " + args;

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError  = hWrite;

    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mc(cmd.begin(), cmd.end());
    mc.push_back(L'\0');

    DWORD rc = 1;
    if (CreateProcessW(nullptr, mc.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                       nullptr, nullptr, &si, &pi)) {
        CloseHandle(hWrite);
        hWrite = nullptr;
        std::string raw;
        char buf[1024];
        DWORD n = 0;
        while (ReadFile(hRead, buf, sizeof(buf), &n, nullptr) && n > 0)
            raw.append(buf, n);
        int wn = MultiByteToWideChar(CP_OEMCP, 0, raw.c_str(), static_cast<int>(raw.size()), nullptr, 0);
        if (wn > 0) {
            out.resize(wn);
            MultiByteToWideChar(CP_OEMCP, 0, raw.c_str(), static_cast<int>(raw.size()), out.data(), wn);
        }
        WaitForSingleObject(pi.hProcess, 60000);
        GetExitCodeProcess(pi.hProcess, &rc);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (hWrite) CloseHandle(hWrite);
    if (hRead) CloseHandle(hRead);
    return rc;
}

std::vector<DriverPkg> FindLegacyPs3Drivers() {
    std::wstring text;
    RunPnputil(L"/enum-drivers", text);

    std::vector<DriverPkg> found;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nextBlank = text.find(L"\r\n\r\n", pos);
        if (nextBlank == std::wstring::npos) nextBlank = text.find(L"\n\n", pos);
        std::wstring block = (nextBlank == std::wstring::npos)
                                 ? text.substr(pos)
                                 : text.substr(pos, nextBlank - pos);
        pos = (nextBlank == std::wstring::npos) ? text.size() : (nextBlank + 2);

        DriverPkg pkg{};
        std::wstring blockLow = ToLower(block);

        auto extractField = [&](const wchar_t* label) -> std::wstring {
            size_t p = block.find(label);
            if (p == std::wstring::npos) return {};
            p += wcslen(label);
            size_t e = block.find_first_of(L"\r\n", p);
            return Trim((e == std::wstring::npos) ? block.substr(p) : block.substr(p, e - p));
        };

        pkg.oemName  = extractField(L"Published Name:");
        pkg.origName = extractField(L"Original Name:");
        pkg.provider = extractField(L"Provider Name:");
        pkg.signer   = extractField(L"Signer Name:");

        if (pkg.oemName.empty()) continue;

        const std::wstring provLow = ToLower(pkg.provider);
        const std::wstring origLow = ToLower(pkg.origName);

        const bool isClEye = (provLow.find(L"code laboratories") != std::wstring::npos) ||
                             (origLow.find(L"ps3eyecamera.inf") != std::wstring::npos);
        const bool isPs3LibUsb = (blockLow.find(L"vid_1415&pid_2000") != std::wstring::npos) &&
                                 (provLow.find(L"libusb") != std::wstring::npos ||
                                  provLow.find(L"libwdi") != std::wstring::npos ||
                                  blockLow.find(L"libusb-win32") != std::wstring::npos ||
                                  blockLow.find(L"libusbk") != std::wstring::npos);
        const bool isPsCam4Win = (provLow.find(L"pscam4win") != std::wstring::npos);

        if (isClEye || isPs3LibUsb || isPsCam4Win) {
            found.push_back(pkg);
        }
    }
    return found;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    const AppLang lang = LoadInstalledLanguage();
    const bool tr = (lang == AppLang::Turkish);
    const wchar_t* title = tr ? L"PS3 Eye - Eski Sürücü Temizleyici" : L"PS3 Eye - Old Driver Cleaner";

    auto pkgs = FindLegacyPs3Drivers();
    if (pkgs.empty()) {
        MessageBoxW(nullptr,
                    tr ? L"Çakışan eski bir PS3 Eye sürücüsü (CL-Eye / libusb / PSCam4Win) bulunamadı.\n\nKurulumu doğrudan başlatabilirsiniz."
                       : L"No conflicting legacy PS3 Eye drivers (CL-Eye / libusb / PSCam4Win) were found.\n\nYou can run Setup right away.",
                    title, MB_OK | MB_ICONINFORMATION);
        return 0;
    }

    std::wstring msg = tr ? L"Aşağıdaki eski PS3 Eye sürücü paketleri bulundu:\n\n"
                          : L"The following legacy PS3 Eye driver packages were found:\n\n";
    for (const auto& p : pkgs) {
        msg += L"• " + p.oemName + L"  (" + p.provider + L" — " + p.origName + L")\n";
    }
    msg += tr ? L"\nHepsini Windows sürücü deposundan kaldırmak istiyor musunuz?\n(Diğer USB aygıtlarınıza dokunulmaz.)"
              : L"\nRemove all of them from the Windows Driver Store?\n(Unrelated USB devices will not be affected.)";

    if (MessageBoxW(nullptr, msg.c_str(), title, MB_YESNO | MB_ICONQUESTION) != IDYES)
        return 0;

    int removed = 0;
    for (const auto& p : pkgs) {
        std::wstring out;
        if (RunPnputil(L"/delete-driver " + p.oemName + L" /uninstall /force", out) == 0)
            ++removed;
    }

    wchar_t doneMsg[320];
    swprintf_s(doneMsg,
               tr ? L"%d eski sürücü paketi kaldırıldı.\n\nŞimdi PS3 Eye kamerasının USB kablosunu çıkarıp tekrar takın, ardından PS3EyeCamera-Setup.exe'yi çalıştırın."
                  : L"Removed %d legacy driver package(s).\n\nUnplug and replug your PS3 Eye camera, then run PS3EyeCamera-Setup.exe.",
               removed);
    MessageBoxW(nullptr, doneMsg, title, MB_OK | MB_ICONINFORMATION);
    return 0;
}
