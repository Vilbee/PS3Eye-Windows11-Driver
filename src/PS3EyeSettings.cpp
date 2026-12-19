#include "Common.h"
#include "Localization.h"

#include <mfreadwrite.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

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

constexpr UINT WM_APP_NEW_FRAME = WM_APP + 1;
constexpr UINT WM_APP_STATUS    = WM_APP + 2;

enum ControlId {
    ID_CMB_RES = 1001,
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

HBRUSH g_bgBrush   = nullptr;
HBRUSH g_cardBrush = nullptr;
HFONT  g_font      = nullptr;
HFONT  g_fontBold  = nullptr;

HWND g_hwnd = nullptr;
HWND g_cmbRes = nullptr, g_cmbFps = nullptr;
HWND g_chkAutoGain = nullptr, g_sldGain = nullptr, g_lblGainVal = nullptr;
HWND g_sldExp = nullptr, g_lblExpVal = nullptr;
HWND g_chkAwb = nullptr, g_sldRed = nullptr, g_lblRedVal = nullptr;
HWND g_sldGreen = nullptr, g_lblGreenVal = nullptr;
HWND g_sldBlue = nullptr, g_lblBlueVal = nullptr;
HWND g_chkFlipH = nullptr, g_chkFlipV = nullptr;
HWND g_lblStatus = nullptr;

Ps3EyeSettings g_settings{};
PreferredMode  g_mode{};
AppLang        g_lang = AppLang::English;
const SettingsStrings* g_str = nullptr;
bool g_updatingUi = false;

std::atomic<bool>     g_previewRunning{ false };
std::atomic<uint32_t> g_modeSwitchGen{ 0 };
std::thread           g_previewThread;
std::mutex            g_frameMutex;
std::vector<uint8_t>  g_rgbFrame;
int                   g_frameW = 0;
int                   g_frameH = 0;
wchar_t               g_statusText[180] = L"";

bool SaveAllToRegistry(const Ps3EyeSettings& s, const PreferredMode& m) {
    HKEY key = nullptr;
    LSTATUS st = RegOpenKeyExW(HKEY_LOCAL_MACHINE, kSettingsRegPath, 0,
                               KEY_READ | KEY_WRITE, &key);
    if (st != ERROR_SUCCESS) {
        st = RegCreateKeyExW(HKEY_LOCAL_MACHINE, kSettingsRegPath, 0, nullptr, 0,
                             KEY_READ | KEY_WRITE, nullptr, &key, nullptr);
    }
    if (st != ERROR_SUCCESS)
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

inline uint8_t ClampByte(int v) {
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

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
            const int r = (298 * c + 409 * e + 128) >> 8;
            const int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
            const int b = (298 * c + 516 * d + 128) >> 8;
            dst[0] = ClampByte(b);
            dst[1] = ClampByte(g);
            dst[2] = ClampByte(r);
            dst[3] = 255;
            dst += 4;
        }
    }
}

void Yuy2ToBgr32(const uint8_t* yuy2, uint8_t* bgr, int w, int h) {
    const int pairs = (w * h) / 2;
    for (int i = 0; i < pairs; ++i) {
        const int y0 = static_cast<int>(yuy2[0]) - 16;
        const int u  = static_cast<int>(yuy2[1]) - 128;
        const int y1 = static_cast<int>(yuy2[2]) - 16;
        const int v  = static_cast<int>(yuy2[3]) - 128;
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
            WCHAR* name = nullptr;
            UINT32 cch = 0;
            devs[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &cch);
            if (name && wcsstr(name, L"PS3 Eye")) {
                devs[i]->ActivateObject(IID_PPV_ARGS(&src));
            }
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
            Sleep(1000);
            continue;
        }

        IMFSourceReader* reader = nullptr;
        if (FAILED(MFCreateSourceReaderFromMediaSource(src, nullptr, &reader)) || !reader) {
            SetStatus(g_str->readerFailed);
            src->Shutdown();
            src->Release();
            Sleep(1000);
            continue;
        }

        // Select the native media type matching the user's chosen resolution & FPS
        for (DWORD mtIdx = 0; mtIdx < 64; ++mtIdx) {
            IMFMediaType* mt = nullptr;
            if (FAILED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, mtIdx, &mt)) || !mt)
                break;
            UINT32 w = 0, h = 0, fn = 0, fd = 1;
            GUID sub{};
            MFGetAttributeSize(mt, MF_MT_FRAME_SIZE, &w, &h);
            MFGetAttributeRatio(mt, MF_MT_FRAME_RATE, &fn, &fd);
            mt->GetGUID(MF_MT_SUBTYPE, &sub);
            const uint32_t fps = fd ? (fn / fd) : 0;
            if (w == want.width && h == want.height && fps == want.fps &&
                (IsEqualGUID(sub, MFVideoFormat_NV12) || IsEqualGUID(sub, MFVideoFormat_YUY2))) {
                reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, mt);
                mt->Release();
                break;
            }
            mt->Release();
        }

        IMFMediaType* curType = nullptr;
        UINT32 curW = want.width, curH = want.height, fpsNum = want.fps, fpsDen = 1;
        GUID curSub = MFVideoFormat_NV12;
        if (SUCCEEDED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &curType)) && curType) {
            MFGetAttributeSize(curType, MF_MT_FRAME_SIZE, &curW, &curH);
            MFGetAttributeRatio(curType, MF_MT_FRAME_RATE, &fpsNum, &fpsDen);
            curType->GetGUID(MF_MT_SUBTYPE, &curSub);
            curType->Release();
        }

        std::vector<uint8_t> localRgb(static_cast<size_t>(curW) * curH * 4);
        ULONGLONG fpsWindowStart = GetTickCount64();
        int fpsFrames = 0;

        while (g_previewRunning.load(std::memory_order_acquire) &&
               g_modeSwitchGen.load(std::memory_order_acquire) == myGen) {
            DWORD streamIdx = 0, flags = 0;
            LONGLONG ts = 0;
            IMFSample* sample = nullptr;
            HRESULT hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0,
                                            &streamIdx, &flags, &ts, &sample);
            if (FAILED(hr)) {
                SetStatus(g_str->streamLost);
                break;
            }
            if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                if (SUCCEEDED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &curType)) && curType) {
                    MFGetAttributeSize(curType, MF_MT_FRAME_SIZE, &curW, &curH);
                    MFGetAttributeRatio(curType, MF_MT_FRAME_RATE, &fpsNum, &fpsDen);
                    curType->GetGUID(MF_MT_SUBTYPE, &curSub);
                    curType->Release();
                    localRgb.resize(static_cast<size_t>(curW) * curH * 4);
                }
            }
            if (sample) {
                IMFMediaBuffer* buf = nullptr;
                if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && buf) {
                    BYTE* p = nullptr;
                    DWORD len = 0;
                    if (SUCCEEDED(buf->Lock(&p, nullptr, &len))) {
                        if (IsEqualGUID(curSub, MFVideoFormat_NV12) && len >= curW * curH * 3 / 2) {
                            Nv12ToBgr32(p, localRgb.data(), static_cast<int>(curW), static_cast<int>(curH));
                        } else if (IsEqualGUID(curSub, MFVideoFormat_YUY2) && len >= curW * curH * 2) {
                            Yuy2ToBgr32(p, localRgb.data(), static_cast<int>(curW), static_cast<int>(curH));
                        }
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

        // Small pause before re-opening on mode switch so FrameServer releases cleanly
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
    const size_t count   = isQvga ? (sizeof(kQvgaFps) / sizeof(kQvgaFps[0]))
                                  : (sizeof(kVgaFps)  / sizeof(kVgaFps[0]));
    int selIdx = 0;
    for (size_t i = 0; i < count; ++i) {
        wchar_t buf[32];
        swprintf_s(buf, L"%u FPS", list[i]);
        LRESULT idx = SendMessageW(g_cmbFps, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(buf));
        SendMessageW(g_cmbFps, CB_SETITEMDATA, static_cast<WPARAM>(idx), static_cast<LPARAM>(list[i]));
        if (list[i] == selectFps)
            selIdx = static_cast<int>(idx);
    }
    SendMessageW(g_cmbFps, CB_SETCURSEL, static_cast<WPARAM>(selIdx), 0);
    g_mode.fps = static_cast<uint32_t>(SendMessageW(g_cmbFps, CB_GETITEMDATA, static_cast<WPARAM>(selIdx), 0));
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
    EnableWindow(g_sldGain, manualExp);
    EnableWindow(g_sldExp, manualExp);

    const BOOL manualWb = g_settings.autoWhiteBalance ? FALSE : TRUE;
    EnableWindow(g_sldRed, manualWb);
    EnableWindow(g_sldGreen, manualWb);
    EnableWindow(g_sldBlue, manualWb);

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

void OnModeChanged(bool resolutionChanged) {
    if (g_updatingUi) return;
    g_updatingUi = true;
    const LRESULT resSel = SendMessageW(g_cmbRes, CB_GETCURSEL, 0, 0);
    const bool isQvga = (resSel == 1);
    g_mode.width  = isQvga ? 320 : 640;
    g_mode.height = isQvga ? 240 : 480;

    if (resolutionChanged) {
        const uint32_t defaultFps = isQvga ? 125 : 75;
        PopulateFpsCombo(isQvga, defaultFps);
    } else {
        const LRESULT fpsSel = SendMessageW(g_cmbFps, CB_GETCURSEL, 0, 0);
        if (fpsSel >= 0) {
            g_mode.fps = static_cast<uint32_t>(SendMessageW(g_cmbFps, CB_GETITEMDATA, static_cast<WPARAM>(fpsSel), 0));
        }
    }
    g_updatingUi = false;

    SaveAllToRegistry(g_settings, g_mode);
    g_modeSwitchGen.fetch_add(1, std::memory_order_release);
}

HWND MakeLabel(HWND parent, const wchar_t* text, int x, int y, int w, int h, int id = 0, bool bold = false, DWORD extra = 0) {
    HWND hw = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_NOPREFIX | extra,
                              x, y, w, h, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(bold ? g_fontBold : g_font), TRUE);
    return hw;
}

HWND MakeCheck(HWND parent, const wchar_t* text, int x, int y, int w, int id) {
    HWND hw = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                              x, y, w, 24, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    return hw;
}

HWND MakeSlider(HWND parent, int x, int y, int w, int minV, int maxV, int id) {
    HWND hw = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS,
                              x, y, w, 26, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(hw, TBM_SETRANGE, TRUE, MAKELONG(minV, maxV));
    return hw;
}

HWND MakeCombo(HWND parent, int x, int y, int w, int id) {
    HWND hw = CreateWindowExW(0, L"COMBOBOX", L"",
                              WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                              x, y, w, 220, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    return hw;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g_hwnd = hwnd;
            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));

            g_bgBrush   = CreateSolidBrush(kBgColor);
            g_cardBrush = CreateSolidBrush(kCardColor);
            g_font      = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            g_fontBold  = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");

            int y = 18;
            MakeLabel(hwnd, g_str->header, kPanelX, y, kPanelW, 24, 0, true);
            y += 32;

            // Resolution & FPS side by side
            MakeLabel(hwnd, g_str->resolution, kPanelX, y, 140, 18);
            MakeLabel(hwnd, g_str->fps, kPanelX + 154, y, 140, 18);
            y += 22;
            g_cmbRes = MakeCombo(hwnd, kPanelX, y, 142, ID_CMB_RES);
            SendMessageW(g_cmbRes, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"640 x 480"));
            SendMessageW(g_cmbRes, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"320 x 240"));
            g_cmbFps = MakeCombo(hwnd, kPanelX + 154, y, 142, ID_CMB_FPS);
            y += 40;

            g_chkAutoGain = MakeCheck(hwnd, g_str->autoGainExp, kPanelX, y, kPanelW, ID_CHK_AUTOGAIN);
            y += 30;

            MakeLabel(hwnd, g_str->gain, kPanelX, y, 220, 20);
            g_lblGainVal = MakeLabel(hwnd, L"20", kPanelX + 240, y, 50, 20, ID_LBL_GAIN_VAL, false, SS_RIGHT);
            y += 22;
            g_sldGain = MakeSlider(hwnd, kPanelX, y, kPanelW, 0, 63, ID_SLD_GAIN);
            y += 34;

            MakeLabel(hwnd, g_str->exposure, kPanelX, y, 220, 20);
            g_lblExpVal = MakeLabel(hwnd, L"120", kPanelX + 240, y, 50, 20, ID_LBL_EXP_VAL, false, SS_RIGHT);
            y += 22;
            g_sldExp = MakeSlider(hwnd, kPanelX, y, kPanelW, 0, 255, ID_SLD_EXPOSURE);
            y += 38;

            g_chkAwb = MakeCheck(hwnd, g_str->autoWhiteBalance, kPanelX, y, kPanelW, ID_CHK_AWB);
            y += 30;

            MakeLabel(hwnd, g_str->red, kPanelX, y, 220, 20);
            g_lblRedVal = MakeLabel(hwnd, L"128", kPanelX + 240, y, 50, 20, ID_LBL_RED_VAL, false, SS_RIGHT);
            y += 22;
            g_sldRed = MakeSlider(hwnd, kPanelX, y, kPanelW, 0, 255, ID_SLD_RED);
            y += 30;

            MakeLabel(hwnd, g_str->green, kPanelX, y, 220, 20);
            g_lblGreenVal = MakeLabel(hwnd, L"128", kPanelX + 240, y, 50, 20, ID_LBL_GREEN_VAL, false, SS_RIGHT);
            y += 22;
            g_sldGreen = MakeSlider(hwnd, kPanelX, y, kPanelW, 0, 255, ID_SLD_GREEN);
            y += 30;

            MakeLabel(hwnd, g_str->blue, kPanelX, y, 220, 20);
            g_lblBlueVal = MakeLabel(hwnd, L"128", kPanelX + 240, y, 50, 20, ID_LBL_BLUE_VAL, false, SS_RIGHT);
            y += 22;
            g_sldBlue = MakeSlider(hwnd, kPanelX, y, kPanelW, 0, 255, ID_SLD_BLUE);
            y += 36;

            g_chkFlipH = MakeCheck(hwnd, g_str->flipH, kPanelX, y, 140, ID_CHK_FLIPH);
            g_chkFlipV = MakeCheck(hwnd, g_str->flipV, kPanelX + 150, y, 140, ID_CHK_FLIPV);
            y += 36;

            HWND btnReset = CreateWindowExW(0, L"BUTTON", g_str->resetBtn,
                                            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                            kPanelX, y, kPanelW, 34, hwnd,
                                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_BTN_RESET)), nullptr, nullptr);
            SendMessageW(btnReset, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);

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
            RECT rc{};
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, g_bgBrush);
            return 1;
        }

        case WM_COMMAND: {
            const int id = LOWORD(wp);
            const int code = HIWORD(wp);
            if (id == ID_CMB_RES && code == CBN_SELCHANGE) {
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

        case WM_HSCROLL: {
            ReadSlidersAndSave();
            return 0;
        }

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
                              0, 0, g_frameW, g_frameH,
                              g_rgbFrame.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
            } else {
                FillRect(hdc, &frameRc, g_cardBrush);
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, kMutedText);
                SelectObject(hdc, g_font);
                DrawTextW(hdc, g_str->connecting, -1, &frameRc,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_DESTROY: {
            g_previewRunning.store(false, std::memory_order_release);
            if (g_previewThread.joinable())
                g_previewThread.join();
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
    g_lang = LoadInstalledLanguage();
    g_str  = &GetSettingsStrings(g_lang);

    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInst;
    wc.hIcon         = LoadIconW(hInst, MAKEINTRESOURCEW(101));
    wc.hIconSm       = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(kBgColor);
    wc.lpszClassName = L"PS3EyeSettingsWindow";
    RegisterClassExW(&wc);

    RECT rc{ 0, 0, kWinW, kWinH };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    AdjustWindowRect(&rc, style, FALSE);

    HWND hwnd = CreateWindowExW(
        0, wc.lpszClassName, g_str->winTitle,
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
