#pragma once

#include <windows.h>
#include <winusb.h>
#include <cstdint>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <string>

namespace ps3vcam {

// WinUSB DeviceInterfaceGUID installed by PSCam4Win's usb_device.inf for
// USB\VID_1415&PID_2000&MI_00.
inline constexpr GUID kPs3EyeWinUsbGuid =
    { 0x4bcc4c51, 0x4249, 0x4ae8, { 0x98, 0xbf, 0x35, 0x6b, 0x2c, 0x53, 0x0e, 0x77 } };

struct Ps3EyeSettings {
    bool    autoGain         = true;
    uint8_t gain             = 20;    // 0..63
    uint8_t exposure         = 120;   // 0..255
    bool    autoWhiteBalance = true;
    uint8_t redBalance       = 128;   // 0..255
    uint8_t greenBalance     = 128;   // 0..255
    uint8_t blueBalance      = 128;   // 0..255
    bool    flipH            = false;
    bool    flipV            = false;
};

// Native WinUSB driver for Sony PlayStation 3 Eye (OV534 + OV772x).
// Streams 8-bit RAW Bayer (GRBG) over overlapped RAW_IO bulk transfers and
// debayers directly to YUY2 in a single cache-friendly pass.
class Ps3EyeWinUsb {
public:
    Ps3EyeWinUsb();
    ~Ps3EyeWinUsb();

    Ps3EyeWinUsb(const Ps3EyeWinUsb&) = delete;
    Ps3EyeWinUsb& operator=(const Ps3EyeWinUsb&) = delete;

    // Finds the first PS3 Eye WinUSB interface path. Returns empty if not found.
    static std::wstring FindDevicePath();

    // Opens the WinUSB device, initializes OV534/OV772x, and starts streaming.
    bool Start(uint32_t width, uint32_t height, uint16_t fps, const Ps3EyeSettings& settings);

    // Stops streaming, turns off LED, restores modified OV534 registers, and
    // closes the WinUSB handle immediately.
    void Stop();

    bool IsRunning() const { return _running.load(std::memory_order_acquire); }

    // Waits up to timeoutMs for a frame newer than lastFrameSeq, debayers into
    // outYuy2 (must hold width * height * 2 bytes), and writes the new sequence
    // number to outFrameSeq. Returns true if a fresh frame was written.
    bool GetNextFrameYuy2(uint8_t* outYuy2, uint32_t expectedW, uint32_t expectedH,
                          uint64_t lastFrameSeq, uint64_t& outFrameSeq, uint32_t timeoutMs);

    // Live sensor controls (safe to call while streaming).
    void ApplySettings(const Ps3EyeSettings& s);
    void SetAutoGain(bool enable);
    void SetGain(uint8_t val);
    void SetExposure(uint8_t val);
    void SetAutoWhiteBalance(bool enable);
    void SetRedBalance(uint8_t val);
    void SetGreenBalance(uint8_t val);
    void SetBlueBalance(uint8_t val);
    void SetFlip(bool h, bool v);

    Ps3EyeSettings GetSettings() const;
    uint32_t Width() const { return _width; }
    uint32_t Height() const { return _height; }
    uint16_t ActualFps() const { return _actualFps; }
    uint64_t FramesCompleted() const { return _frameSeq.load(std::memory_order_relaxed); }
    uint64_t FramesDropped() const { return _framesDropped.load(std::memory_order_relaxed); }
    DWORD    LastError() const { return _lastError; }

private:
    enum class PacketType { Discard, First, Inter, Last };

    bool OpenUsb();
    void CloseUsb();

    void CaptureRegIfClean(uint16_t reg);
    void RestoreWrittenRegs();

    bool    Ov534RegWrite(uint16_t reg, uint8_t val);
    uint8_t Ov534RegRead(uint16_t reg);
    bool    SccbCheckStatus();
    void    SccbRegWrite(uint8_t reg, uint8_t val);
    uint8_t SccbRegRead(uint8_t reg);
    void    RegWriteArray(const uint8_t (*data)[2], size_t count);
    void    SccbWriteArray(const uint8_t (*data)[2], size_t count);
    void    SetLed(bool on);
    uint16_t SetFrameRate(uint16_t desiredFps, bool dryRun);

    void CaptureThreadProc();
    void ScanPackets(const uint8_t* data, uint32_t len);
    void FrameAdd(PacketType type, const uint8_t* data, uint32_t len);

    static void DebayerYuy2(int width, int height, const uint8_t* inBayer,
                            uint8_t* outYuy2, bool flipV, uint8_t* rgbRowScratch);

    static constexpr int      kNumTransfers = 6;
    static constexpr uint32_t kTransferSize = 65536; // 128 * 512 (bulk max packet size)

    mutable std::mutex _ctrlMutex;
    HANDLE                 _devHandle = INVALID_HANDLE_VALUE;
    WINUSB_INTERFACE_HANDLE _usbHandle = nullptr;
    UCHAR                  _bulkInPipe = 0;
    DWORD                  _lastError = 0;

    uint8_t _regSaved[256]{};
    bool    _regDirty[256]{};
    bool    _restoringRegs = false;

    uint32_t       _width = 640;
    uint32_t       _height = 480;
    uint16_t       _actualFps = 75;
    uint32_t       _bayerFrameSize = 640 * 480;
    Ps3EyeSettings _settings{};

    std::atomic<bool> _running{ false };
    HANDLE            _stopEvent = nullptr;
    std::thread       _captureThread;

    // Packet reassembly state (owned exclusively by capture thread)
    PacketType _lastPktType = PacketType::Discard;
    uint32_t   _lastPts = 0;
    uint16_t   _lastFid = 0;
    uint32_t   _curFrameLen = 0;
    uint8_t*   _writeBuf = nullptr;

    // Double-buffered Bayer storage: capture thread writes into _bayerBuf[writeIdx],
    // publishes into _bayerBuf[readyIdx] under _frameMutex.
    uint8_t*                _bayerBuf[2]{ nullptr, nullptr };
    uint8_t*                _bayerCopyBuf = nullptr;
    int                     _writeIdx = 0;
    int                     _readyIdx = 1;
    std::mutex              _frameMutex;
    std::condition_variable _frameCv;
    std::atomic<uint64_t>   _frameSeq{ 0 };
    std::atomic<uint64_t>   _framesDropped{ 0 };
    bool                    _aborted = false;

    uint8_t _rgbRowScratch[640 * 3]{};
};

} // namespace ps3vcam
