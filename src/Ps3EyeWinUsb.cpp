#include "Ps3EyeWinUsb.h"

#include <setupapi.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace ps3vcam {

namespace {

constexpr uint8_t OV534_REG_ADDRESS   = 0xf1;
constexpr uint8_t OV534_REG_SUBADDR   = 0xf2;
constexpr uint8_t OV534_REG_WRITE     = 0xf3;
constexpr uint8_t OV534_REG_READ      = 0xf4;
constexpr uint8_t OV534_REG_OPERATION = 0xf5;
constexpr uint8_t OV534_REG_STATUS    = 0xf6;

constexpr uint8_t OV534_OP_WRITE_3 = 0x37;
constexpr uint8_t OV534_OP_WRITE_2 = 0x33;
constexpr uint8_t OV534_OP_READ_2  = 0xf9;

constexpr uint8_t UVC_STREAM_ERR = (1u << 6);
constexpr uint8_t UVC_STREAM_PTS = (1u << 2);
constexpr uint8_t UVC_STREAM_EOF = (1u << 1);
constexpr uint8_t UVC_STREAM_FID = (1u << 0);

static const uint8_t kOv534InitData[][2] = {
    { 0xe7, 0x3a },
    { OV534_REG_ADDRESS, 0x42 },

    { 0x92, 0x01 },
    { 0x93, 0x18 },
    { 0x94, 0x10 },
    { 0x95, 0x10 },
    { 0xE2, 0x00 },
    { 0xE7, 0x3E },

    { 0x96, 0x00 },
    { 0x97, 0x20 },
    { 0x97, 0x20 },
    { 0x97, 0x20 },
    { 0x97, 0x0A },
    { 0x97, 0x3F },
    { 0x97, 0x4A },
    { 0x97, 0x20 },
    { 0x97, 0x15 },
    { 0x97, 0x0B },

    { 0x8E, 0x40 },
    { 0x1F, 0x81 },
    { 0xC0, 0x50 },
    { 0xC1, 0x3C },
    { 0xC2, 0x01 },
    { 0xC3, 0x01 },
    { 0x50, 0x89 },
    { 0x88, 0x08 },
    { 0x8D, 0x00 },
    { 0x8E, 0x00 },

    { 0x1C, 0x00 }, // V_FMT
    { 0x1D, 0x00 }, // RAW8 mode
    { 0x1D, 0x02 }, // payload size 0x0200 * 4 = 2048 bytes
    { 0x1D, 0x00 },

    { 0x1D, 0x01 }, // frame size 0x012C00 * 4 = 307200 bytes (640x480 @ 8bpp)
    { 0x1D, 0x2C },
    { 0x1D, 0x00 },

    { 0x1C, 0x0A }, // V_CNTL0
    { 0x1D, 0x08 }, // enable UVC header
    { 0x1D, 0x0E },

    { 0x34, 0x05 },
    { 0xE3, 0x04 },
    { 0x89, 0x00 },
    { 0x76, 0x00 },
    { 0xE7, 0x2E },
    { 0x31, 0xF9 },
    { 0x25, 0x42 },
    { 0x21, 0xF0 },
    { 0xE5, 0x04 },
};

static const uint8_t kOv772xInitData[][2] = {
    { 0x12, 0x80 }, // reset
    { 0x3D, 0x00 },
    { 0x12, 0x01 }, // Processed Bayer RAW (8-bit)

    { 0x11, 0x01 },
    { 0x14, 0x40 },
    { 0x15, 0x00 },
    { 0x63, 0xAA }, // AWB
    { 0x64, 0x87 },
    { 0x66, 0x00 },
    { 0x67, 0x02 },
    { 0x17, 0x26 },
    { 0x18, 0xA0 },
    { 0x19, 0x07 },
    { 0x1A, 0xF0 },
    { 0x29, 0xA0 },
    { 0x2A, 0x00 },
    { 0x2C, 0xF0 },
    { 0x20, 0x10 },
    { 0x4E, 0x0F },
    { 0x3E, 0xF3 },
    { 0x0D, 0x41 },
    { 0x32, 0x00 },
    { 0x13, 0xF0 },
    { 0x22, 0x7F },
    { 0x23, 0x03 },
    { 0x24, 0x40 },
    { 0x25, 0x30 },
    { 0x26, 0xA1 },
    { 0x2A, 0x00 },
    { 0x2B, 0x00 },
    { 0x13, 0xF7 },
    { 0x0C, 0xC0 },

    { 0x11, 0x00 },
    { 0x0D, 0x41 },
    { 0x8E, 0x00 }, // de-noise threshold
};

static const uint8_t kBridgeStartVga[][2] = {
    { 0x1c, 0x00 },
    { 0x1d, 0x00 },
    { 0x1d, 0x02 },
    { 0x1d, 0x00 },
    { 0x1d, 0x01 }, // 307200 bytes
    { 0x1d, 0x2C },
    { 0x1d, 0x00 },
    { 0xc0, 0x50 },
    { 0xc1, 0x3c },
};

static const uint8_t kSensorStartVga[][2] = {
    { 0x12, 0x01 },
    { 0x17, 0x26 },
    { 0x18, 0xa0 },
    { 0x19, 0x07 },
    { 0x1a, 0xf0 },
    { 0x29, 0xa0 },
    { 0x2c, 0xf0 },
    { 0x65, 0x20 },
};

static const uint8_t kBridgeStartQvga[][2] = {
    { 0x1c, 0x00 },
    { 0x1d, 0x00 },
    { 0x1d, 0x02 },
    { 0x1d, 0x00 },
    { 0x1d, 0x00 }, // 76800 bytes
    { 0x1d, 0x4b },
    { 0x1d, 0x00 },
    { 0xc0, 0x28 },
    { 0xc1, 0x1e },
};

static const uint8_t kSensorStartQvga[][2] = {
    { 0x12, 0x41 },
    { 0x17, 0x3f },
    { 0x18, 0x50 },
    { 0x19, 0x03 },
    { 0x1a, 0x78 },
    { 0x29, 0x50 },
    { 0x2c, 0x78 },
    { 0x65, 0x2f },
};

static inline bool IsFifoPort(uint16_t reg) {
    return reg == 0x1C || reg == 0x1D;
}

static void DebayerRowRgb(const uint8_t* sourceRow, int frameWidth, bool greenFirst, uint8_t* rgb) {
    const int sourceStride = frameWidth;
    const uint8_t* source = sourceRow;
    const uint8_t* sourceEnd = source + (sourceStride - 2);
    uint8_t* dest = rgb + 3;

    if (greenFirst) {
        dest[0] = static_cast<uint8_t>((source[1] + source[sourceStride * 2 + 1] + 1) >> 1);
        dest[1] = source[sourceStride + 1];
        dest[2] = static_cast<uint8_t>((source[sourceStride] + source[sourceStride + 2] + 1) >> 1);

        source++;
        dest += 3;

        for (; source <= sourceEnd - 2; source += 2, dest += 6) {
            dest[0] = static_cast<uint8_t>((source[0] + source[2] + source[sourceStride * 2] + source[sourceStride * 2 + 2] + 2) >> 2);
            dest[1] = static_cast<uint8_t>((source[1] + source[sourceStride] + source[sourceStride + 2] + source[sourceStride * 2 + 1] + 2) >> 2);
            dest[2] = source[sourceStride + 1];

            dest[3] = static_cast<uint8_t>((source[2] + source[sourceStride * 2 + 2] + 1) >> 1);
            dest[4] = source[sourceStride + 2];
            dest[5] = static_cast<uint8_t>((source[sourceStride + 1] + source[sourceStride + 3] + 1) >> 1);
        }
    } else {
        for (; source <= sourceEnd - 2; source += 2, dest += 6) {
            dest[0] = source[sourceStride + 1];
            dest[1] = static_cast<uint8_t>((source[1] + source[sourceStride] + source[sourceStride + 2] + source[sourceStride * 2 + 1] + 2) >> 2);
            dest[2] = static_cast<uint8_t>((source[0] + source[2] + source[sourceStride * 2] + source[sourceStride * 2 + 2] + 2) >> 2);

            dest[3] = static_cast<uint8_t>((source[sourceStride + 1] + source[sourceStride + 3] + 1) >> 1);
            dest[4] = source[sourceStride + 2];
            dest[5] = static_cast<uint8_t>((source[2] + source[sourceStride * 2 + 2] + 1) >> 1);
        }
    }

    if (source < sourceEnd) {
        dest[0] = static_cast<uint8_t>((source[0] + source[2] + source[sourceStride * 2] + source[sourceStride * 2 + 2] + 2) >> 2);
        dest[1] = static_cast<uint8_t>((source[1] + source[sourceStride] + source[sourceStride + 2] + source[sourceStride * 2 + 1] + 2) >> 2);
        dest[2] = source[sourceStride + 1];
    }

    rgb[0] = rgb[3];
    rgb[1] = rgb[4];
    rgb[2] = rgb[5];
    uint8_t* last = rgb + static_cast<size_t>(frameWidth - 1) * 3;
    last[0] = last[-3];
    last[1] = last[-2];
    last[2] = last[-1];
}

static void RgbRowToYuy2(const uint8_t* rgb, uint8_t* out, int frameWidth) {
    for (int x = 0; x < frameWidth; x += 2) {
        const int r0 = rgb[0], g0 = rgb[1], b0 = rgb[2];
        const int r1 = rgb[3], g1 = rgb[4], b1 = rgb[5];
        const int r = (r0 + r1 + 1) >> 1;
        const int g = (g0 + g1 + 1) >> 1;
        const int b = (b0 + b1 + 1) >> 1;

        out[0] = static_cast<uint8_t>(((66 * r0 + 129 * g0 + 25 * b0 + 128) >> 8) + 16);
        out[1] = static_cast<uint8_t>(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
        out[2] = static_cast<uint8_t>(((66 * r1 + 129 * g1 + 25 * b1 + 128) >> 8) + 16);
        out[3] = static_cast<uint8_t>(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);

        rgb += 6;
        out += 4;
    }
}

} // namespace

Ps3EyeWinUsb::Ps3EyeWinUsb() = default;

Ps3EyeWinUsb::~Ps3EyeWinUsb() {
    Stop();
}

std::wstring Ps3EyeWinUsb::FindDevicePath() {
    // Try the PSCam4Win WinUSB interface GUID first.
    GUID guid = kPs3EyeWinUsbGuid;
    HDEVINFO devInfo = SetupDiGetClassDevsW(&guid, nullptr, nullptr,
                                            DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devInfo == INVALID_HANDLE_VALUE)
        return {};

    std::wstring result;
    SP_DEVICE_INTERFACE_DATA ifData{};
    ifData.cbSize = sizeof(ifData);

    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(devInfo, nullptr, &guid, i, &ifData); ++i) {
        DWORD requiredSize = 0;
        SetupDiGetDeviceInterfaceDetailW(devInfo, &ifData, nullptr, 0, &requiredSize, nullptr);
        if (requiredSize == 0)
            continue;
        std::vector<uint8_t> buf(requiredSize);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (SetupDiGetDeviceInterfaceDetailW(devInfo, &ifData, detail, requiredSize, nullptr, nullptr)) {
            result = detail->DevicePath;
            break;
        }
    }

    SetupDiDestroyDeviceInfoList(devInfo);
    return result;
}

bool Ps3EyeWinUsb::OpenUsb() {
    std::wstring path = FindDevicePath();
    if (path.empty()) {
        _lastError = ERROR_DEVICE_NOT_CONNECTED;
        return false;
    }

    _devHandle = CreateFileW(
        path.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED,
        nullptr);

    if (_devHandle == INVALID_HANDLE_VALUE) {
        _lastError = GetLastError();
        return false;
    }

    if (!WinUsb_Initialize(_devHandle, &_usbHandle)) {
        _lastError = GetLastError();
        CloseHandle(_devHandle);
        _devHandle = INVALID_HANDLE_VALUE;
        return false;
    }

    // Locate bulk IN endpoint on interface 0.
    USB_INTERFACE_DESCRIPTOR ifaceDesc{};
    if (!WinUsb_QueryInterfaceSettings(_usbHandle, 0, &ifaceDesc)) {
        _lastError = GetLastError();
        CloseUsb();
        return false;
    }

    _bulkInPipe = 0;
    for (UCHAR p = 0; p < ifaceDesc.bNumEndpoints; ++p) {
        WINUSB_PIPE_INFORMATION pipeInfo{};
        if (WinUsb_QueryPipe(_usbHandle, 0, p, &pipeInfo)) {
            if (pipeInfo.PipeType == UsbdPipeTypeBulk && USB_ENDPOINT_DIRECTION_IN(pipeInfo.PipeId)) {
                _bulkInPipe = pipeInfo.PipeId;
                break;
            }
        }
    }

    if (_bulkInPipe == 0) {
        _lastError = ERROR_INVALID_PARAMETER;
        CloseUsb();
        return false;
    }

    // Configure control transfer timeout and high-throughput RAW_IO on bulk IN.
    ULONG ctrlTimeout = 500;
    WinUsb_SetPipePolicy(_usbHandle, 0, PIPE_TRANSFER_TIMEOUT, sizeof(ctrlTimeout), &ctrlTimeout);

    UCHAR rawIo = 1;
    WinUsb_SetPipePolicy(_usbHandle, _bulkInPipe, RAW_IO, sizeof(rawIo), &rawIo);

    UCHAR autoClearStall = 1;
    WinUsb_SetPipePolicy(_usbHandle, _bulkInPipe, AUTO_CLEAR_STALL, sizeof(autoClearStall), &autoClearStall);

    WinUsb_ResetPipe(_usbHandle, _bulkInPipe);
    return true;
}

void Ps3EyeWinUsb::CloseUsb() {
    if (_usbHandle) {
        WinUsb_Free(_usbHandle);
        _usbHandle = nullptr;
    }
    if (_devHandle != INVALID_HANDLE_VALUE) {
        CloseHandle(_devHandle);
        _devHandle = INVALID_HANDLE_VALUE;
    }
    _bulkInPipe = 0;
}

void Ps3EyeWinUsb::CaptureRegIfClean(uint16_t reg) {
    if (_restoringRegs || reg > 0xFF || IsFifoPort(reg))
        return;
    if (_regDirty[reg] || !_usbHandle)
        return;
    _regDirty[reg] = true;
    _regSaved[reg] = Ov534RegRead(reg);
}

void Ps3EyeWinUsb::RestoreWrittenRegs() {
    if (!_usbHandle)
        return;
    _restoringRegs = true;
    for (uint16_t r = 0; r <= 0xFF; ++r) {
        if (_regDirty[r])
            Ov534RegWrite(r, _regSaved[r]);
    }
    _restoringRegs = false;
    memset(_regDirty, 0, sizeof(_regDirty));
}

bool Ps3EyeWinUsb::Ov534RegWrite(uint16_t reg, uint8_t val) {
    if (!_usbHandle)
        return false;
    CaptureRegIfClean(reg);
    WINUSB_SETUP_PACKET pkt{};
    pkt.RequestType = 0x40; // Host-to-device | Vendor | Device
    pkt.Request     = 0x01;
    pkt.Value       = 0x0000;
    pkt.Index       = reg;
    pkt.Length      = 1;
    ULONG transferred = 0;
    return WinUsb_ControlTransfer(_usbHandle, pkt, &val, 1, &transferred, nullptr) != FALSE;
}

uint8_t Ps3EyeWinUsb::Ov534RegRead(uint16_t reg) {
    if (!_usbHandle)
        return 0;
    WINUSB_SETUP_PACKET pkt{};
    pkt.RequestType = 0xC0; // Device-to-host | Vendor | Device
    pkt.Request     = 0x01;
    pkt.Value       = 0x0000;
    pkt.Index       = reg;
    pkt.Length      = 1;
    uint8_t val = 0;
    ULONG transferred = 0;
    WinUsb_ControlTransfer(_usbHandle, pkt, &val, 1, &transferred, nullptr);
    return val;
}

bool Ps3EyeWinUsb::SccbCheckStatus() {
    for (int i = 0; i < 5; ++i) {
        const uint8_t status = Ov534RegRead(OV534_REG_STATUS);
        if (status == 0x00)
            return true;
        if (status == 0x04)
            return false;
    }
    return false;
}

void Ps3EyeWinUsb::SccbRegWrite(uint8_t reg, uint8_t val) {
    Ov534RegWrite(OV534_REG_SUBADDR, reg);
    Ov534RegWrite(OV534_REG_WRITE, val);
    Ov534RegWrite(OV534_REG_OPERATION, OV534_OP_WRITE_3);
    SccbCheckStatus();
}

uint8_t Ps3EyeWinUsb::SccbRegRead(uint8_t reg) {
    Ov534RegWrite(OV534_REG_SUBADDR, reg);
    Ov534RegWrite(OV534_REG_OPERATION, OV534_OP_WRITE_2);
    SccbCheckStatus();
    Ov534RegWrite(OV534_REG_OPERATION, OV534_OP_READ_2);
    SccbCheckStatus();
    return Ov534RegRead(OV534_REG_READ);
}

void Ps3EyeWinUsb::RegWriteArray(const uint8_t (*data)[2], size_t count) {
    for (size_t i = 0; i < count; ++i)
        Ov534RegWrite(data[i][0], data[i][1]);
}

void Ps3EyeWinUsb::SccbWriteArray(const uint8_t (*data)[2], size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (data[i][0] != 0xFF) {
            SccbRegWrite(data[i][0], data[i][1]);
        } else {
            SccbRegRead(data[i][1]);
            SccbRegWrite(0xFF, 0x00);
        }
    }
}

void Ps3EyeWinUsb::SetLed(bool on) {
    uint8_t data = Ov534RegRead(0x21);
    data |= 0x80;
    Ov534RegWrite(0x21, data);

    data = Ov534RegRead(0x23);
    if (on)
        data |= 0x80;
    else
        data &= ~0x80;
    Ov534RegWrite(0x23, data);

    if (!on) {
        data = Ov534RegRead(0x21);
        data &= ~0x80;
        Ov534RegWrite(0x21, data);
    }
}

uint16_t Ps3EyeWinUsb::SetFrameRate(uint16_t desiredFps, bool dryRun) {
    struct RateEntry { uint16_t fps; uint8_t r11; uint8_t r0d; uint8_t re5; };
    static const RateEntry kRatesVga[] = {
        { 75, 0x01, 0x81, 0x02 },
        { 60, 0x00, 0x41, 0x04 },
        { 50, 0x01, 0x41, 0x02 },
        { 40, 0x02, 0xc1, 0x04 },
        { 30, 0x04, 0x81, 0x02 },
        { 25, 0x00, 0x01, 0x02 },
        { 20, 0x04, 0x41, 0x02 },
        { 15, 0x09, 0x81, 0x02 },
    };
    static const RateEntry kRatesQvga[] = {
        { 187, 0x01, 0x81, 0x02 },
        { 150, 0x00, 0x41, 0x04 },
        { 137, 0x02, 0xc1, 0x02 },
        { 125, 0x01, 0x41, 0x02 },
        { 100, 0x02, 0xc1, 0x04 },
        {  90, 0x03, 0x81, 0x02 },
        {  75, 0x04, 0x81, 0x02 },
        {  60, 0x04, 0xc1, 0x04 },
        {  50, 0x04, 0x41, 0x02 },
        {  30, 0x04, 0x41, 0x04 },
    };

    const RateEntry* table = (_width == 640) ? kRatesVga : kRatesQvga;
    size_t count = (_width == 640) ? (sizeof(kRatesVga) / sizeof(kRatesVga[0]))
                                   : (sizeof(kRatesQvga) / sizeof(kRatesQvga[0]));

    const RateEntry* chosen = &table[count - 1];
    for (size_t i = 0; i < count; ++i) {
        if (desiredFps >= table[i].fps) {
            chosen = &table[i];
            break;
        }
    }

    if (!dryRun) {
        SccbRegWrite(0x11, chosen->r11);
        SccbRegWrite(0x0d, chosen->r0d);
        Ov534RegWrite(0xe5, chosen->re5);
    }
    return chosen->fps;
}

bool Ps3EyeWinUsb::Start(uint32_t width, uint32_t height, uint16_t fps, const Ps3EyeSettings& settings) {
    Stop();

    std::lock_guard<std::mutex> lock(_ctrlMutex);
    _lastError = 0;
    memset(_regSaved, 0, sizeof(_regSaved));
    memset(_regDirty, 0, sizeof(_regDirty));
    _restoringRegs = false;

    if (width <= 320 && height <= 240 && width > 0 && height > 0) {
        _width = 320;
        _height = 240;
    } else {
        _width = 640;
        _height = 480;
    }
    _bayerFrameSize = _width * _height;
    _actualFps = SetFrameRate(fps, true);
    _settings = settings;

    if (!OpenUsb())
        return false;

    // Reset bridge & sensor
    Ov534RegWrite(0xe7, 0x3a);
    Ov534RegWrite(0xe0, 0x08);
    Sleep(100);

    Ov534RegWrite(OV534_REG_ADDRESS, 0x42);
    SccbRegWrite(0x12, 0x80);
    Sleep(10);

    // Probe sensor ID
    SccbRegRead(0x0a);
    (void)SccbRegRead(0x0a);
    SccbRegRead(0x0b);
    (void)SccbRegRead(0x0b);

    // Initialize bridge & sensor registers
    RegWriteArray(kOv534InitData, sizeof(kOv534InitData) / sizeof(kOv534InitData[0]));
    SetLed(true);
    SccbWriteArray(kOv772xInitData, sizeof(kOv772xInitData) / sizeof(kOv772xInitData[0]));
    Ov534RegWrite(0xe0, 0x09);

    if (_width == 320) {
        RegWriteArray(kBridgeStartQvga, sizeof(kBridgeStartQvga) / sizeof(kBridgeStartQvga[0]));
        SccbWriteArray(kSensorStartQvga, sizeof(kSensorStartQvga) / sizeof(kSensorStartQvga[0]));
    } else {
        RegWriteArray(kBridgeStartVga, sizeof(kBridgeStartVga) / sizeof(kBridgeStartVga[0]));
        SccbWriteArray(kSensorStartVga, sizeof(kSensorStartVga) / sizeof(kSensorStartVga[0]));
    }

    SetFrameRate(_actualFps, false);

    // Apply sensor controls (without re-acquiring _ctrlMutex)
    {
        uint8_t com8 = SccbRegRead(0x13);
        if (_settings.autoWhiteBalance) {
            com8 |= 0x02;
            SccbRegWrite(0x63, 0xe0);
        } else {
            com8 &= ~0x02;
            SccbRegWrite(0x63, 0xAA);
        }
        if (_settings.autoGain) {
            com8 |= 0x05;
            SccbRegWrite(0x13, com8);
            SccbRegWrite(0x64, SccbRegRead(0x64) | 0x03);
        } else {
            com8 &= ~0x05;
            SccbRegWrite(0x13, com8);
            SccbRegWrite(0x64, SccbRegRead(0x64) & 0xFC);
            uint8_t g = _settings.gain;
            switch (g & 0x30) {
                case 0x00: g = (g & 0x0F); break;
                case 0x10: g = (g & 0x0F) | 0x30; break;
                case 0x20: g = (g & 0x0F) | 0x70; break;
                case 0x30: g = (g & 0x0F) | 0xF0; break;
            }
            SccbRegWrite(0x00, g);
            SccbRegWrite(0x08, static_cast<uint8_t>(_settings.exposure >> 7));
            SccbRegWrite(0x10, static_cast<uint8_t>(_settings.exposure << 1));
        }
        if (!_settings.autoWhiteBalance) {
            SccbRegWrite(0x02, _settings.redBalance);
            SccbRegWrite(0x03, _settings.greenBalance);
            SccbRegWrite(0x01, _settings.blueBalance);
        }
        uint8_t c = SccbRegRead(0x0c);
        c &= ~0xc0;
        if (!_settings.flipH) c |= 0x40;
        if (!_settings.flipV) c |= 0x80;
        SccbRegWrite(0x0c, c);
    }

    // Allocate double-buffered Bayer frame storage + consumer scratch copy
    _bayerBuf[0] = new (std::nothrow) uint8_t[_bayerFrameSize];
    _bayerBuf[1] = new (std::nothrow) uint8_t[_bayerFrameSize];
    _bayerCopyBuf = new (std::nothrow) uint8_t[_bayerFrameSize];
    if (!_bayerBuf[0] || !_bayerBuf[1] || !_bayerCopyBuf) {
        delete[] _bayerBuf[0]; _bayerBuf[0] = nullptr;
        delete[] _bayerBuf[1]; _bayerBuf[1] = nullptr;
        delete[] _bayerCopyBuf; _bayerCopyBuf = nullptr;
        SetLed(false);
        RestoreWrittenRegs();
        CloseUsb();
        return false;
    }
    memset(_bayerBuf[0], 0, _bayerFrameSize);
    memset(_bayerBuf[1], 0, _bayerFrameSize);
    _writeIdx = 0;
    _readyIdx = 1;
    _writeBuf = _bayerBuf[_writeIdx];
    _lastPktType = PacketType::Discard;
    _lastPts = 0;
    _lastFid = 0;
    _curFrameLen = 0;
    _frameSeq.store(0, std::memory_order_relaxed);
    _framesDropped.store(0, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> fl(_frameMutex);
        _aborted = false;
    }

    _stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!_stopEvent) {
        delete[] _bayerBuf[0]; _bayerBuf[0] = nullptr;
        delete[] _bayerBuf[1]; _bayerBuf[1] = nullptr;
        SetLed(false);
        RestoreWrittenRegs();
        CloseUsb();
        return false;
    }

    // Start streaming on bridge
    WinUsb_FlushPipe(_usbHandle, _bulkInPipe);
    SetLed(true);
    Ov534RegWrite(0xe0, 0x00);

    _running.store(true, std::memory_order_release);
    _captureThread = std::thread(&Ps3EyeWinUsb::CaptureThreadProc, this);
    return true;
}

void Ps3EyeWinUsb::Stop() {
    const bool wasRunning = _running.exchange(false, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> fl(_frameMutex);
        _aborted = true;
    }
    _frameCv.notify_all();

    if (_stopEvent)
        SetEvent(_stopEvent);

    // Abort pending bulk reads so the capture thread wakes up immediately.
    if (wasRunning && _usbHandle && _bulkInPipe) {
        WinUsb_AbortPipe(_usbHandle, _bulkInPipe);
    }

    if (_captureThread.joinable())
        _captureThread.join();

    std::lock_guard<std::mutex> lock(_ctrlMutex);
    if (_usbHandle) {
        if (wasRunning) {
            Ov534RegWrite(0xe0, 0x09); // stop stream
            SetLed(false);
        }
        RestoreWrittenRegs();
        CloseUsb();
    }

    if (_stopEvent) {
        CloseHandle(_stopEvent);
        _stopEvent = nullptr;
    }

    delete[] _bayerBuf[0]; _bayerBuf[0] = nullptr;
    delete[] _bayerBuf[1]; _bayerBuf[1] = nullptr;
    delete[] _bayerCopyBuf; _bayerCopyBuf = nullptr;
    _writeBuf = nullptr;
}

void Ps3EyeWinUsb::CaptureThreadProc() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    std::vector<uint8_t> rawBuf(static_cast<size_t>(kNumTransfers) * kTransferSize);
    OVERLAPPED ov[kNumTransfers]{};
    bool inFlight[kNumTransfers]{};

    for (int i = 0; i < kNumTransfers; ++i) {
        ov[i].hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }

    auto submitOne = [&](int idx) -> bool {
        ResetEvent(ov[idx].hEvent);
        ov[idx].Internal = 0;
        ov[idx].InternalHigh = 0;
        ov[idx].Offset = 0;
        ov[idx].OffsetHigh = 0;
        ULONG readLen = 0;
        uint8_t* ptr = rawBuf.data() + static_cast<size_t>(idx) * kTransferSize;
        BOOL ok = WinUsb_ReadPipe(_usbHandle, _bulkInPipe, ptr, kTransferSize, &readLen, &ov[idx]);
        if (ok) {
            // Synchronous completion: signal event so FIFO loop picks it up in order.
            SetEvent(ov[idx].hEvent);
            inFlight[idx] = true;
            return true;
        }
        DWORD err = GetLastError();
        if (err == ERROR_IO_PENDING) {
            inFlight[idx] = true;
            return true;
        }
        inFlight[idx] = false;
        return false;
    };

    // Prime the ring of overlapped reads
    bool anySubmitted = false;
    for (int i = 0; i < kNumTransfers; ++i) {
        if (submitOne(i))
            anySubmitted = true;
    }

    int nextIdx = 0;
    while (anySubmitted && _running.load(std::memory_order_acquire)) {
        if (!inFlight[nextIdx]) {
            // Device likely unplugged or fatal pipe error
            break;
        }

        HANDLE waitHandles[2] = { _stopEvent, ov[nextIdx].hEvent };
        DWORD waitRes = WaitForMultipleObjects(2, waitHandles, FALSE, 2000);
        if (waitRes == WAIT_OBJECT_0) {
            break; // Stop requested
        }
        if (waitRes == WAIT_OBJECT_0 + 1) {
            ULONG transferred = 0;
            BOOL ok = WinUsb_GetOverlappedResult(_usbHandle, &ov[nextIdx], &transferred, FALSE);
            inFlight[nextIdx] = false;

            if (ok && transferred > 0) {
                uint8_t* ptr = rawBuf.data() + static_cast<size_t>(nextIdx) * kTransferSize;
                ScanPackets(ptr, transferred);
            } else if (!ok) {
                DWORD err = GetLastError();
                if (err == ERROR_OPERATION_ABORTED || err == ERROR_DEVICE_NOT_CONNECTED ||
                    err == ERROR_GEN_FAILURE) {
                    break;
                }
            }

            if (_running.load(std::memory_order_acquire)) {
                if (!submitOne(nextIdx))
                    break;
            }
            nextIdx = (nextIdx + 1) % kNumTransfers;
        } else if (waitRes == WAIT_TIMEOUT) {
            // No USB data for 2 seconds; check if still running
            if (!_running.load(std::memory_order_acquire))
                break;
        } else {
            break;
        }
    }

    // Cancel and reap any remaining overlapped I/O before freeing rawBuf!
    WinUsb_AbortPipe(_usbHandle, _bulkInPipe);
    for (int i = 0; i < kNumTransfers; ++i) {
        if (inFlight[i]) {
            ULONG dummy = 0;
            WinUsb_GetOverlappedResult(_usbHandle, &ov[i], &dummy, TRUE);
            inFlight[i] = false;
        }
        if (ov[i].hEvent)
            CloseHandle(ov[i].hEvent);
    }

    {
        std::lock_guard<std::mutex> fl(_frameMutex);
        _aborted = true;
    }
    _frameCv.notify_all();
}

void Ps3EyeWinUsb::FrameAdd(PacketType type, const uint8_t* data, uint32_t len) {
    if (type == PacketType::First) {
        _curFrameLen = 0;
    } else {
        if (_lastPktType == PacketType::Discard) {
            if (type == PacketType::Last) {
                _lastPktType = type;
                _curFrameLen = 0;
            }
            return;
        }
        if (_lastPktType == PacketType::Last)
            return;
    }

    if (len > 0) {
        if (_curFrameLen + len > _bayerFrameSize) {
            type = PacketType::Discard;
            _curFrameLen = 0;
            _framesDropped.fetch_add(1, std::memory_order_relaxed);
        } else {
            memcpy(_writeBuf + _curFrameLen, data, len);
            _curFrameLen += len;
        }
    }

    _lastPktType = type;

    if (type == PacketType::Last) {
        _curFrameLen = 0;
        {
            std::lock_guard<std::mutex> fl(_frameMutex);
            std::swap(_writeIdx, _readyIdx);
            _writeBuf = _bayerBuf[_writeIdx];
            _frameSeq.fetch_add(1, std::memory_order_release);
        }
        _frameCv.notify_one();
    }
}

void Ps3EyeWinUsb::ScanPackets(const uint8_t* data, uint32_t len) {
    uint32_t remaining = len;
    constexpr uint32_t kPayloadLen = 2048;

    while (remaining > 0) {
        const uint32_t chunk = (remaining < kPayloadLen) ? remaining : kPayloadLen;

        if (chunk < 12 || data[0] != 12 || (data[1] & UVC_STREAM_ERR) || !(data[1] & UVC_STREAM_PTS)) {
            FrameAdd(PacketType::Discard, nullptr, 0);
        } else {
            const uint32_t thisPts = (static_cast<uint32_t>(data[5]) << 24) |
                                     (static_cast<uint32_t>(data[4]) << 16) |
                                     (static_cast<uint32_t>(data[3]) << 8)  |
                                      static_cast<uint32_t>(data[2]);
            const uint16_t thisFid = (data[1] & UVC_STREAM_FID) ? 1 : 0;

            if (thisPts != _lastPts || thisFid != _lastFid) {
                if (_lastPktType == PacketType::Inter) {
                    _framesDropped.fetch_add(1, std::memory_order_relaxed);
                    FrameAdd(PacketType::Discard, nullptr, 0);
                }
                _lastPts = thisPts;
                _lastFid = thisFid;
                FrameAdd(PacketType::First, data + 12, chunk - 12);
            } else if (data[1] & UVC_STREAM_EOF) {
                _lastPts = 0;
                if (_curFrameLen + (chunk - 12) != _bayerFrameSize) {
                    _framesDropped.fetch_add(1, std::memory_order_relaxed);
                    FrameAdd(PacketType::Discard, nullptr, 0);
                } else {
                    FrameAdd(PacketType::Last, data + 12, chunk - 12);
                }
            } else {
                FrameAdd(PacketType::Inter, data + 12, chunk - 12);
            }
        }

        remaining -= chunk;
        data += chunk;
    }
}

bool Ps3EyeWinUsb::GetNextFrameYuy2(uint8_t* outYuy2, uint32_t expectedW, uint32_t expectedH,
                                    uint64_t lastFrameSeq, uint64_t& outFrameSeq, uint32_t timeoutMs) {
    if (!outYuy2 || expectedW != _width || expectedH != _height)
        return false;

    std::unique_lock<std::mutex> lock(_frameMutex);
    const bool ok = _frameCv.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&]() {
        return _aborted || _frameSeq.load(std::memory_order_acquire) != lastFrameSeq;
    });

    if (!ok || _aborted || !_bayerBuf[_readyIdx])
        return false;

    const uint64_t seq = _frameSeq.load(std::memory_order_acquire);
    if (seq == lastFrameSeq)
        return false;

    if (!_bayerCopyBuf)
        return false;
    memcpy(_bayerCopyBuf, _bayerBuf[_readyIdx], _bayerFrameSize);
    const bool flipV = _settings.flipV;
    lock.unlock();

    DebayerYuy2(static_cast<int>(_width), static_cast<int>(_height),
                _bayerCopyBuf, outYuy2, flipV, _rgbRowScratch);
    outFrameSeq = seq;
    return true;
}

void Ps3EyeWinUsb::DebayerYuy2(int width, int height, const uint8_t* inBayer,
                               uint8_t* outYuy2, bool flipV, uint8_t* rgbRowScratch) {
    const int sourceStride = width;
    const int outStride = width * 2;
    const uint8_t* sourceRow = inBayer;

    for (int y = 0; y < height - 2; sourceRow += sourceStride, ++y) {
        const bool greenFirst = (y % 2) == (flipV ? 1 : 0);
        DebayerRowRgb(sourceRow, width, greenFirst, rgbRowScratch);
        RgbRowToYuy2(rgbRowScratch, outYuy2 + static_cast<size_t>(y + 1) * outStride, width);
    }

    memcpy(outYuy2, outYuy2 + outStride, outStride);
    memcpy(outYuy2 + static_cast<size_t>(height - 1) * outStride,
           outYuy2 + static_cast<size_t>(height - 2) * outStride, outStride);
}

Ps3EyeSettings Ps3EyeWinUsb::GetSettings() const {
    std::lock_guard<std::mutex> lock(_ctrlMutex);
    return _settings;
}

void Ps3EyeWinUsb::ApplySettings(const Ps3EyeSettings& s) {
    SetFlip(s.flipH, s.flipV);
    SetAutoWhiteBalance(s.autoWhiteBalance);
    SetAutoGain(s.autoGain);
    if (!s.autoGain) {
        SetGain(s.gain);
        SetExposure(s.exposure);
    }
    if (!s.autoWhiteBalance) {
        SetRedBalance(s.redBalance);
        SetGreenBalance(s.greenBalance);
        SetBlueBalance(s.blueBalance);
    }
}

void Ps3EyeWinUsb::SetAutoGain(bool enable) {
    std::lock_guard<std::mutex> lock(_ctrlMutex);
    _settings.autoGain = enable;
    if (!_usbHandle) return;
    uint8_t com8 = SccbRegRead(0x13);
    if (enable) {
        com8 |= 0x05;
        if (_settings.autoWhiteBalance) com8 |= 0x02;
        SccbRegWrite(0x13, com8);
        SccbRegWrite(0x64, SccbRegRead(0x64) | 0x03);
    } else {
        com8 &= ~0x05;
        if (_settings.autoWhiteBalance) com8 |= 0x02; else com8 &= ~0x02;
        SccbRegWrite(0x13, com8);
        SccbRegWrite(0x64, SccbRegRead(0x64) & 0xFC);
        uint8_t g = _settings.gain;
        switch (g & 0x30) {
            case 0x00: g = (g & 0x0F); break;
            case 0x10: g = (g & 0x0F) | 0x30; break;
            case 0x20: g = (g & 0x0F) | 0x70; break;
            case 0x30: g = (g & 0x0F) | 0xF0; break;
        }
        SccbRegWrite(0x00, g);
        SccbRegWrite(0x08, static_cast<uint8_t>(_settings.exposure >> 7));
        SccbRegWrite(0x10, static_cast<uint8_t>(_settings.exposure << 1));
    }
}

void Ps3EyeWinUsb::SetGain(uint8_t val) {
    std::lock_guard<std::mutex> lock(_ctrlMutex);
    if (val > 63) val = 63;
    _settings.gain = val;
    if (!_usbHandle) return;
    uint8_t g = val;
    switch (g & 0x30) {
        case 0x00: g = (g & 0x0F); break;
        case 0x10: g = (g & 0x0F) | 0x30; break;
        case 0x20: g = (g & 0x0F) | 0x70; break;
        case 0x30: g = (g & 0x0F) | 0xF0; break;
    }
    SccbRegWrite(0x00, g);
}

void Ps3EyeWinUsb::SetExposure(uint8_t val) {
    std::lock_guard<std::mutex> lock(_ctrlMutex);
    _settings.exposure = val;
    if (!_usbHandle) return;
    SccbRegWrite(0x08, static_cast<uint8_t>(val >> 7));
    SccbRegWrite(0x10, static_cast<uint8_t>(val << 1));
}

void Ps3EyeWinUsb::SetAutoWhiteBalance(bool enable) {
    std::lock_guard<std::mutex> lock(_ctrlMutex);
    _settings.autoWhiteBalance = enable;
    if (!_usbHandle) return;
    uint8_t com8 = SccbRegRead(0x13);
    if (enable) {
        com8 |= 0x02;
        SccbRegWrite(0x63, 0xe0);
    } else {
        com8 &= ~0x02;
        SccbRegWrite(0x63, 0xAA);
    }
    SccbRegWrite(0x13, com8);
}

void Ps3EyeWinUsb::SetRedBalance(uint8_t val) {
    std::lock_guard<std::mutex> lock(_ctrlMutex);
    _settings.redBalance = val;
    if (_usbHandle) SccbRegWrite(0x02, val);
}

void Ps3EyeWinUsb::SetGreenBalance(uint8_t val) {
    std::lock_guard<std::mutex> lock(_ctrlMutex);
    _settings.greenBalance = val;
    if (_usbHandle) SccbRegWrite(0x03, val);
}

void Ps3EyeWinUsb::SetBlueBalance(uint8_t val) {
    std::lock_guard<std::mutex> lock(_ctrlMutex);
    _settings.blueBalance = val;
    if (_usbHandle) SccbRegWrite(0x01, val);
}

void Ps3EyeWinUsb::SetFlip(bool h, bool v) {
    std::lock_guard<std::mutex> lock(_ctrlMutex);
    _settings.flipH = h;
    _settings.flipV = v;
    if (!_usbHandle) return;
    uint8_t val = SccbRegRead(0x0c);
    val &= ~0xc0;
    if (!h) val |= 0x40;
    if (!v) val |= 0x80;
    SccbRegWrite(0x0c, val);
}

} // namespace ps3vcam
