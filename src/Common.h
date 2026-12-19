#pragma once

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <cstdint>
#include <cstring>
#include "Ps3EyeWinUsb.h"

namespace ps3vcam {

// Unique CLSID for our pure on-demand PS3 Eye Virtual Camera COM Media Source.
// {A9E4F7C1-5B2D-4E83-91D6-3C8A7F2E1B04} (Installed System mode)
inline constexpr GUID CLSID_PS3EyeOnDemandVCam =
    { 0xa9e4f7c1, 0x5b2d, 0x4e83, { 0x91, 0xd6, 0x3c, 0x8a, 0x7f, 0x2e, 0x1b, 0x04 } };

// Separate CLSID for zero-trace Portable Session mode so it never conflicts
// with an installed copy.
// {A9E4F7C1-5B2D-4E83-91D6-3C8A7F2E1B05}
inline constexpr GUID CLSID_PS3EyePortableVCam =
    { 0xa9e4f7c1, 0x5b2d, 0x4e83, { 0x91, 0xd6, 0x3c, 0x8a, 0x7f, 0x2e, 0x1b, 0x05 } };

inline constexpr const wchar_t* kVCamClsidString         = L"{A9E4F7C1-5B2D-4E83-91D6-3C8A7F2E1B04}";
inline constexpr const wchar_t* kVCamPortableClsidString = L"{A9E4F7C1-5B2D-4E83-91D6-3C8A7F2E1B05}";
inline constexpr const wchar_t* kVCamFriendlyName = L"PS3 Eye Camera";
inline constexpr const wchar_t* kSettingsRegPath  = L"SOFTWARE\\PS3EyeOnDemand";
inline constexpr const wchar_t* kLogFilePath      = L"C:\\ProgramData\\PS3EyeOnDemand\\vcam.log";

// Load settings + generation counter from HKLM\SOFTWARE\PS3EyeOnDemand.
inline DWORD LoadSettingsGeneration() {
    HKEY key = nullptr;
    DWORD gen = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kSettingsRegPath, 0, KEY_READ, &key) == ERROR_SUCCESS) {
        DWORD sz = sizeof(gen), type = 0;
        RegQueryValueExW(key, L"Generation", nullptr, &type, reinterpret_cast<BYTE*>(&gen), &sz);
        RegCloseKey(key);
    }
    return gen;
}

// Official Microsoft Media Foundation FrameServer GUIDs (missing from older mingw headers).
inline constexpr GUID kMF_DEVICESTREAM_STREAM_CATEGORY =
    { 0x2939e7b8, 0xa62e, 0x4579, { 0xb6, 0x74, 0xd4, 0x07, 0x3d, 0xfa, 0xbb, 0xba } };

inline constexpr GUID kMF_DEVICESTREAM_STREAM_ID =
    { 0x11bd5120, 0xd124, 0x446b, { 0x88, 0xe6, 0x17, 0x06, 0x02, 0x57, 0xff, 0xf9 } };

inline constexpr GUID kMF_DEVICESTREAM_FRAMESERVER_SHARED =
    { 0x1cb378e9, 0xb279, 0x41d4, { 0xaf, 0x97, 0x34, 0xa2, 0x43, 0xe6, 0x83, 0x20 } };

inline constexpr GUID kMF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES =
    { 0x17145fd1, 0x1b2b, 0x423c, { 0x80, 0x01, 0x2b, 0x68, 0x33, 0xed, 0x35, 0x88 } };

inline constexpr GUID kPINNAME_VIDEO_CAPTURE =
    { 0xfb6c4281, 0x0353, 0x11d1, { 0x90, 0x5f, 0x00, 0x00, 0xc0, 0xcc, 0x16, 0xba } };

inline constexpr GUID kIID_IMFMediaStream2 =
    { 0xc5bc37d6, 0x75c7, 0x46a1, { 0xa1, 0x32, 0x81, 0xb5, 0xf7, 0x23, 0xc2, 0x0f } };

inline constexpr GUID kIID_IKsControl =
    { 0x28f54685, 0x06fd, 0x11d2, { 0xb2, 0x7a, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96 } };

inline constexpr UINT32 kFrameSourceTypeColor = 0x0001;

// Minimal Windows 11 MFCreateVirtualCamera definitions (mfsensorgroup.dll).
enum MFVirtualCameraType_Min {
    MFVirtualCameraType_SoftwareCameraSource = 0,
};

enum MFVirtualCameraLifetime_Min {
    MFVirtualCameraLifetime_Session = 0,
    MFVirtualCameraLifetime_System  = 1,
};

enum MFVirtualCameraAccess_Min {
    MFVirtualCameraAccess_CurrentUser = 0,
    MFVirtualCameraAccess_AllUsers    = 1,
};

struct _DEVPROPKEY_Min;

struct IMFCameraSyncObject_Min : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE WaitOnSignal(DWORD timeOutInMs) = 0;
    virtual void    STDMETHODCALLTYPE Shutdown() = 0;
};

struct IMFVirtualCamera_Min : public IMFAttributes {
    virtual HRESULT STDMETHODCALLTYPE AddDeviceSourceInfo(LPCWSTR DeviceSourceInfo) = 0;
    virtual HRESULT STDMETHODCALLTYPE AddProperty(const _DEVPROPKEY_Min* pKey,
                                                  ULONG Type, const BYTE* pbData, ULONG cbData) = 0;
    virtual HRESULT STDMETHODCALLTYPE AddRegistryEntry(LPCWSTR EntryName, LPCWSTR SubkeyPath,
                                                       DWORD dwRegType, const BYTE* pbData, ULONG cbData) = 0;
    virtual HRESULT STDMETHODCALLTYPE Start(IMFAsyncCallback* pCallback) = 0;
    virtual HRESULT STDMETHODCALLTYPE Stop() = 0;
    virtual HRESULT STDMETHODCALLTYPE Remove() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMediaSource(IMFMediaSource** ppMediaSource) = 0;
    virtual HRESULT STDMETHODCALLTYPE SendCameraProperty(REFGUID propertySet, ULONG propertyId,
                                                         ULONG propertyFlags, void* propertyPayload,
                                                         ULONG propertyPayloadLength, void* data,
                                                         ULONG dataLength, ULONG* dataWritten) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateSyncEvent(REFGUID kseventSet, ULONG kseventId,
                                                      ULONG kseventFlags, HANDLE eventHandle,
                                                      IMFCameraSyncObject_Min** cameraSyncObject) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateSyncSemaphore(REFGUID kseventSet, ULONG kseventId,
                                                          ULONG kseventFlags, HANDLE semaphoreHandle,
                                                          LONG semaphoreAdjustment,
                                                          IMFCameraSyncObject_Min** cameraSyncObject) = 0;
    virtual HRESULT STDMETHODCALLTYPE Shutdown() = 0;
};

typedef HRESULT(STDAPICALLTYPE* PFN_MFCreateVirtualCamera)(
    MFVirtualCameraType_Min type,
    MFVirtualCameraLifetime_Min lifetime,
    MFVirtualCameraAccess_Min access,
    LPCWSTR friendlyName,
    LPCWSTR sourceId,
    const GUID* categories,
    ULONG categoryCount,
    IMFVirtualCamera_Min** virtualCamera);

// Local IMFMediaStream2 & IKsControl declarations (matching Windows SDK vtables).
enum MF_STREAM_STATE_Min {
    MF_STREAM_STATE_STOPPED = 0,
    MF_STREAM_STATE_PAUSED  = 1,
    MF_STREAM_STATE_RUNNING = 2,
};

struct IMFMediaStream2_Min : public IMFMediaStream {
    virtual HRESULT STDMETHODCALLTYPE SetStreamState(MF_STREAM_STATE_Min value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetStreamState(MF_STREAM_STATE_Min* value) = 0;
};

struct IKsControl_Min : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE KsProperty(void* Property, ULONG PropertyLength,
                                                 void* PropertyData, ULONG DataLength,
                                                 ULONG* BytesReturned) = 0;
    virtual HRESULT STDMETHODCALLTYPE KsMethod(void* Method, ULONG MethodLength,
                                               void* MethodData, ULONG DataLength,
                                               ULONG* BytesReturned) = 0;
    virtual HRESULT STDMETHODCALLTYPE KsEvent(void* Event, ULONG EventLength,
                                              void* EventData, ULONG DataLength,
                                              ULONG* BytesReturned) = 0;
};

// YUV helpers
inline uint32_t Yuy2Bytes(uint32_t w, uint32_t h) { return w * h * 2; }
inline uint32_t Nv12Bytes(uint32_t w, uint32_t h) { return w * h * 3 / 2; }

inline void FillBlackYuy2(uint8_t* dst, uint32_t w, uint32_t h) {
    if (!dst) return;
    auto* p = reinterpret_cast<uint32_t*>(dst);
    const size_t words = (static_cast<size_t>(w) * h * 2) / 4;
    for (size_t i = 0; i < words; ++i)
        p[i] = 0x80108010u;
}

inline uint64_t Load64(const uint8_t* p) {
    uint64_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

inline uint64_t AvgBytes8(uint64_t a, uint64_t b) {
    return (a | b) - (((a ^ b) & 0xFEFEFEFEFEFEFEFEULL) >> 1);
}

inline void Yuy2ToNv12(const uint8_t* src, uint8_t* dst, uint32_t w, uint32_t h) {
    const uint32_t srcStride = w * 2;
    uint8_t* dstY  = dst;
    uint8_t* dstUV = dst + static_cast<size_t>(w) * h;

    for (uint32_t y = 0; y < h; y += 2) {
        const uint8_t* p0 = src + y * srcStride;
        const uint8_t* p1 = p0 + srcStride;
        uint8_t* y0 = dstY + y * w;
        uint8_t* y1 = y0 + w;
        uint8_t* uv = dstUV + (y / 2) * w;

        uint32_t x = 0;
        for (; x + 4 <= w; x += 4) {
            const uint64_t a   = Load64(p0);
            const uint64_t b   = Load64(p1);
            const uint64_t avg = AvgBytes8(a, b);

            y0[0] = static_cast<uint8_t>(a);
            y0[1] = static_cast<uint8_t>(a >> 16);
            y0[2] = static_cast<uint8_t>(a >> 32);
            y0[3] = static_cast<uint8_t>(a >> 48);
            y1[0] = static_cast<uint8_t>(b);
            y1[1] = static_cast<uint8_t>(b >> 16);
            y1[2] = static_cast<uint8_t>(b >> 32);
            y1[3] = static_cast<uint8_t>(b >> 48);
            uv[0] = static_cast<uint8_t>(avg >> 8);
            uv[1] = static_cast<uint8_t>(avg >> 24);
            uv[2] = static_cast<uint8_t>(avg >> 40);
            uv[3] = static_cast<uint8_t>(avg >> 56);

            p0 += 8; p1 += 8; y0 += 4; y1 += 4; uv += 4;
        }
        for (; x < w; x += 2) {
            y0[0] = p0[0];
            y0[1] = p0[2];
            y1[0] = p1[0];
            y1[1] = p1[2];
            uv[0] = static_cast<uint8_t>((p0[1] + p1[1] + 1) >> 1);
            uv[1] = static_cast<uint8_t>((p0[3] + p1[3] + 1) >> 1);
            p0 += 4; p1 += 4; y0 += 2; y1 += 2; uv += 2;
        }
    }
}

// Load saved settings from HKLM\SOFTWARE\PS3EyeOnDemand (readable by LOCAL SERVICE).
inline Ps3EyeSettings LoadPersistedSettings() {
    Ps3EyeSettings s{};
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kSettingsRegPath, 0, KEY_READ, &key) == ERROR_SUCCESS) {
        auto readDword = [&](const wchar_t* name, DWORD def) -> DWORD {
            DWORD val = def, sz = sizeof(val), type = 0;
            if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(&val), &sz) == ERROR_SUCCESS &&
                type == REG_DWORD)
                return val;
            return def;
        };
        s.autoGain         = readDword(L"AutoGain", 1) != 0;
        s.gain             = static_cast<uint8_t>(readDword(L"Gain", 20) & 0x3F);
        s.exposure         = static_cast<uint8_t>(readDword(L"Exposure", 120) & 0xFF);
        s.autoWhiteBalance = readDword(L"AutoWhiteBalance", 1) != 0;
        s.redBalance       = static_cast<uint8_t>(readDword(L"RedBalance", 128) & 0xFF);
        s.greenBalance     = static_cast<uint8_t>(readDword(L"GreenBalance", 128) & 0xFF);
        s.blueBalance      = static_cast<uint8_t>(readDword(L"BlueBalance", 128) & 0xFF);
        s.flipH            = readDword(L"FlipH", 0) != 0;
        s.flipV            = readDword(L"FlipV", 0) != 0;
        RegCloseKey(key);
    }
    return s;
}

struct PreferredMode {
    uint32_t width  = 640;
    uint32_t height = 480;
    uint32_t fps    = 75;
};

inline PreferredMode LoadPreferredMode() {
    PreferredMode m{};
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kSettingsRegPath, 0, KEY_READ, &key) == ERROR_SUCCESS) {
        auto readDword = [&](const wchar_t* name, DWORD def) -> DWORD {
            DWORD val = def, sz = sizeof(val), type = 0;
            if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(&val), &sz) == ERROR_SUCCESS &&
                type == REG_DWORD)
                return val;
            return def;
        };
        DWORD w = readDword(L"DefaultWidth", 640);
        DWORD h = readDword(L"DefaultHeight", 480);
        DWORD f = readDword(L"DefaultFps", 75);
        if (w == 320 && h == 240) {
            m.width = 320; m.height = 240;
            m.fps = (f >= 30 && f <= 187) ? f : 125;
        } else {
            m.width = 640; m.height = 480;
            m.fps = (f >= 15 && f <= 75) ? f : 75;
        }
        RegCloseKey(key);
    }
    return m;
}

} // namespace ps3vcam
