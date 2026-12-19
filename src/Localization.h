#pragma once

#include <windows.h>
#include "Common.h"

namespace ps3vcam {

enum class AppLang {
    Turkish,
    English,
};

inline AppLang DetectSystemDefaultLang() {
    LANGID lid = GetUserDefaultUILanguage();
    return (PRIMARYLANGID(lid) == LANG_TURKISH) ? AppLang::Turkish : AppLang::English;
}

inline AppLang LoadInstalledLanguage() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kSettingsRegPath, 0, KEY_READ, &key) == ERROR_SUCCESS) {
        wchar_t buf[16]{};
        DWORD sz = sizeof(buf), type = 0;
        if (RegQueryValueExW(key, L"Language", nullptr, &type,
                             reinterpret_cast<BYTE*>(buf), &sz) == ERROR_SUCCESS &&
            type == REG_SZ) {
            RegCloseKey(key);
            if (_wcsicmp(buf, L"tr") == 0) return AppLang::Turkish;
            if (_wcsicmp(buf, L"en") == 0) return AppLang::English;
        }
        RegCloseKey(key);
    }
    return DetectSystemDefaultLang();
}

struct SettingsStrings {
    const wchar_t* winTitle;
    const wchar_t* header;
    const wchar_t* resolution;
    const wchar_t* fps;
    const wchar_t* autoGainExp;
    const wchar_t* gain;
    const wchar_t* exposure;
    const wchar_t* autoWhiteBalance;
    const wchar_t* red;
    const wchar_t* green;
    const wchar_t* blue;
    const wchar_t* flipH;
    const wchar_t* flipV;
    const wchar_t* resetBtn;
    const wchar_t* connecting;
    const wchar_t* notFound;
    const wchar_t* readerFailed;
    const wchar_t* streamLost;
    const wchar_t* switchingMode;
    const wchar_t* liveStatusFmt;
};

inline const SettingsStrings& GetSettingsStrings(AppLang lang) {
    static const SettingsStrings kTr = {
        L"PS3 Eye Camera - Ayarlar",
        L"PS3 Eye Kamera Ayarları",
        L"Çözünürlük",
        L"Kare Hızı (FPS)",
        L"Otomatik Pozlama ve Kazanç",
        L"Kazanç (Gain)",
        L"Pozlama (Exposure)",
        L"Otomatik Beyaz Dengesi (AWB)",
        L"Kırmızı (Red)",
        L"Yeşil (Green)",
        L"Mavi (Blue)",
        L"Yatay Çevir",
        L"Dikey Çevir",
        L"Varsayılanlara Sıfırla",
        L"PS3 Eye Camera bağlanıyor...",
        L"PS3 Eye Camera bulunamadı. Kurulumu kontrol edin.",
        L"Kamera okuyucu başlatılamadı.",
        L"Kamera akışı kesildi, yeniden bağlanıyor...",
        L"Mod değiştiriliyor...",
        L"Canlı Önizleme: %ux%u @ %.1f FPS",
    };

    static const SettingsStrings kEn = {
        L"PS3 Eye Camera - Settings",
        L"PS3 Eye Camera Settings",
        L"Resolution",
        L"Frame Rate (FPS)",
        L"Auto Exposure & Gain",
        L"Gain",
        L"Exposure",
        L"Auto White Balance (AWB)",
        L"Red Balance",
        L"Green Balance",
        L"Blue Balance",
        L"Flip Horizontal",
        L"Flip Vertical",
        L"Reset to Defaults",
        L"Connecting to PS3 Eye Camera...",
        L"PS3 Eye Camera not found. Please check installation.",
        L"Failed to initialize camera reader.",
        L"Camera stream interrupted, reconnecting...",
        L"Switching mode...",
        L"Live Preview: %ux%u @ %.1f FPS",
    };

    return (lang == AppLang::Turkish) ? kTr : kEn;
}

struct SetupStrings {
    const wchar_t* winTitle;
    const wchar_t* subtitle;
    const wchar_t* langGroup;
    const wchar_t* feature1;
    const wchar_t* feature2;
    const wchar_t* feature3;
    const wchar_t* feature4;
    const wchar_t* readyHint;
    const wchar_t* btnInstall;
    const wchar_t* btnUninstall;
    const wchar_t* btnClose;
    const wchar_t* btnOpenSettings;
    const wchar_t* statusReady;
    const wchar_t* statusAlreadyInstalled;
    const wchar_t* statusInstalling;
    const wchar_t* statusDoneInstall;
    const wchar_t* statusUninstalling;
    const wchar_t* statusDoneUninstall;
    const wchar_t* statusFailedFmt;
    const wchar_t* stepExtract;
    const wchar_t* stepWinUsb;
    const wchar_t* stepRegister;
    const wchar_t* stepShortcut;
    const wchar_t* stepClean;
    const wchar_t* shortcutDesc;
    const wchar_t* uninstallConfirm;
};

inline const SetupStrings& GetSetupStrings(AppLang lang) {
    static const SetupStrings kTr = {
        L"PS3 Eye Camera - Kurulum",
        L"Windows 11 Doğal On-Demand Sürücü ve Ayar Paketi",
        L"Kurulum ve Uygulama Dili",
        L"• Sistem tepsisinde (tray) veya arka planda çalışan program yok",
        L"• Kamera yalnızca bir uygulama açtığında çalışır, bitince anında kapanır",
        L"• 640×480 @ 75 FPS ve 320×240 @ 187 FPS'e kadar tam donanım desteği",
        L"• Bellek Bütünlüğü / Core Isolation ve oyun anti-cheat sistemleriyle uyumlu",
        L"PS3 Eye kameranızın USB'ye takılı olduğundan emin olun, ardından Kur'a tıklayın.",
        L"Kur",
        L"Kaldır",
        L"Kapat",
        L"Ayarları Aç",
        L"Kuruluma hazır.",
        L"PS3 Eye Camera bu bilgisayarda zaten kurulu.",
        L"Kuruluyor, lütfen bekleyin...",
        L"Kurulum tamamlandı!",
        L"Kaldırılıyor, lütfen bekleyin...",
        L"PS3 Eye Camera sürücüsü sistemden tamamen kaldırıldı.",
        L"İşlem sırasında bir hata oluştu (kod: %d). Ayrıntılar yukarıdaki günlükte.",
        L"Dosyalar C:\\Program Files\\PS3EyeOnDemand klasörüne kopyalanıyor...",
        L"PS3 Eye WinUSB sürücüsü ve Windows Frame Server izinleri yapılandırılıyor...",
        L"Windows 11 kalıcı sanal kamera ('PS3 Eye Camera') kaydediliyor...",
        L"Masaüstü ve Başlat Menüsü kısayolları oluşturuluyor...",
        L"Sanal kamera, kayıt defteri ve program dosyaları temizleniyor...",
        L"PS3 Eye Camera Canlı Önizleme ve Ayarları",
        L"PS3 Eye Camera sürücüsünü ve ayar uygulamasını kaldırmak istediğinize emin misiniz?",
    };

    static const SetupStrings kEn = {
        L"PS3 Eye Camera - Setup",
        L"Windows 11 Native On-Demand Camera Driver & Settings",
        L"Installer & Application Language",
        L"• No system tray icon or background executable running when idle",
        L"• Camera powers on only when an app opens it, and sleeps immediately when closed",
        L"• Full hardware support up to 640×480 @ 75 FPS and 320×240 @ 187 FPS",
        L"• Pure user-mode WinUSB — fully compatible with Memory Integrity & anti-cheats",
        L"Make sure your PS3 Eye camera is plugged into USB, then click Install.",
        L"Install",
        L"Uninstall",
        L"Close",
        L"Open Settings",
        L"Ready to install.",
        L"PS3 Eye Camera is already installed on this PC.",
        L"Installing, please wait...",
        L"Installation complete!",
        L"Uninstalling, please wait...",
        L"PS3 Eye Camera driver has been completely removed.",
        L"Operation failed (code: %d). See the log above for details.",
        L"Copying files to C:\\Program Files\\PS3EyeOnDemand...",
        L"Configuring PS3 Eye WinUSB driver and Windows Frame Server permissions...",
        L"Registering Windows 11 on-demand camera ('PS3 Eye Camera')...",
        L"Creating Desktop and Start Menu shortcuts...",
        L"Removing virtual camera, registry entries, and program files...",
        L"PS3 Eye Camera Live Preview & Settings",
        L"Are you sure you want to uninstall the PS3 Eye Camera driver and settings app?",
    };

    return (lang == AppLang::Turkish) ? kTr : kEn;
}

} // namespace ps3vcam
