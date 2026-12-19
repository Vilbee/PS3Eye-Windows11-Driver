#pragma once

#include "Common.h"
#include "Ps3EyeWinUsb.h"
#include <wrl/client.h>
#include <memory>
#include <atomic>

namespace ps3vcam {

using Microsoft::WRL::ComPtr;

void VCamLog(const wchar_t* fmt, ...);
void DllAddRef();
void DllRelease();

class CritSec {
public:
    CritSec()  { InitializeCriticalSection(&_cs); }
    ~CritSec() { DeleteCriticalSection(&_cs); }
    void Lock()   { EnterCriticalSection(&_cs); }
    void Unlock() { LeaveCriticalSection(&_cs); }
private:
    CRITICAL_SECTION _cs;
};

class AutoLock {
public:
    explicit AutoLock(CritSec& cs) : _cs(cs) { _cs.Lock(); }
    ~AutoLock() { _cs.Unlock(); }
private:
    CritSec& _cs;
};

class MediaSource;

class MediaStream final : public IMFMediaStream2_Min, public IKsControl_Min {
public:
    explicit MediaStream(MediaSource* parent);
    ~MediaStream();

    HRESULT Initialize();
    HRESULT Start(const PROPVARIANT* startPosition);
    HRESULT Stop();
    HRESULT Shutdown();

    IMFStreamDescriptor* Descriptor() { return _descriptor.Get(); }
    IMFAttributes* Attributes() { return _attributes.Get(); }
    Ps3EyeWinUsb& Camera() { return _camera; }

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // IMFMediaEventGenerator
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback* pCallback, IUnknown* punkState) override;
    STDMETHODIMP EndGetEvent(IMFAsyncResult* pResult, IMFMediaEvent** ppEvent) override;
    STDMETHODIMP GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) override;
    STDMETHODIMP QueueEvent(MediaEventType met, REFGUID guidExtendedType,
                            HRESULT hrStatus, const PROPVARIANT* pvValue) override;

    // IMFMediaStream
    STDMETHODIMP GetMediaSource(IMFMediaSource** ppMediaSource) override;
    STDMETHODIMP GetStreamDescriptor(IMFStreamDescriptor** ppStreamDescriptor) override;
    STDMETHODIMP RequestSample(IUnknown* pToken) override;

    // IMFMediaStream2
    STDMETHODIMP SetStreamState(MF_STREAM_STATE_Min value) override;
    STDMETHODIMP GetStreamState(MF_STREAM_STATE_Min* value) override;

    // IKsControl
    STDMETHODIMP KsProperty(void*, ULONG, void*, ULONG, ULONG*) override;
    STDMETHODIMP KsMethod(void*, ULONG, void*, ULONG, ULONG*) override;
    STDMETHODIMP KsEvent(void*, ULONG, void*, ULONG, ULONG*) override;

private:
    HRESULT CreateMediaType(uint32_t width, uint32_t height, uint32_t fps,
                            GUID subtype, IMFMediaType** ppType);
    HRESULT DeliverSample(IUnknown* token, uint64_t generation);

    LONG    _refCount = 1;
    CritSec _lock;
    CritSec _deliverLock; // Always acquired BEFORE _lock

    MediaSource*                _parent = nullptr;
    ComPtr<IMFMediaSource>      _parentRef;
    ComPtr<IMFMediaEventQueue>  _queue;
    ComPtr<IMFStreamDescriptor> _descriptor;
    ComPtr<IMFAttributes>       _attributes;

    MF_STREAM_STATE_Min _state = MF_STREAM_STATE_STOPPED;
    bool                _shutdown = false;
    uint64_t            _generation = 0;
    LONGLONG            _lastTimestamp = 0;

    GUID     _subtype = MFVideoFormat_NV12;
    uint32_t _width = 640;
    uint32_t _height = 480;
    uint32_t _fps = 75;
    uint32_t _frameBytes = 0;
    LONGLONG _frameDuration = 133333; // 75 fps in 100ns units

    Ps3EyeWinUsb               _camera;
    Ps3EyeSettings             _settings{};
    DWORD                      _settingsGen = 0;
    ULONGLONG                  _nextSettingsCheckTick = 0;
    std::shared_ptr<uint8_t[]> _stagingYuy2;
    uint64_t                   _lastFrameSeq = 0;
    uint64_t                   _deliveredCount = 0;
    ULONGLONG                  _nextReconnectTick = 0;
};

class MediaSource final : public IMFMediaSourceEx, public IMFGetService, public IKsControl_Min {
public:
    MediaSource();
    ~MediaSource();

    HRESULT Initialize(IMFAttributes* activationAttributes);

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // IMFMediaEventGenerator
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback* pCallback, IUnknown* punkState) override;
    STDMETHODIMP EndGetEvent(IMFAsyncResult* pResult, IMFMediaEvent** ppEvent) override;
    STDMETHODIMP GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) override;
    STDMETHODIMP QueueEvent(MediaEventType met, REFGUID guidExtendedType,
                            HRESULT hrStatus, const PROPVARIANT* pvValue) override;

    // IMFMediaSource
    STDMETHODIMP CreatePresentationDescriptor(IMFPresentationDescriptor** ppPD) override;
    STDMETHODIMP GetCharacteristics(DWORD* pdwCharacteristics) override;
    STDMETHODIMP Pause() override;
    STDMETHODIMP Shutdown() override;
    STDMETHODIMP Start(IMFPresentationDescriptor* pPD, const GUID* pguidTimeFormat,
                       const PROPVARIANT* pvarStartPosition) override;
    STDMETHODIMP Stop() override;

    // IMFMediaSourceEx
    STDMETHODIMP GetSourceAttributes(IMFAttributes** ppAttributes) override;
    STDMETHODIMP GetStreamAttributes(DWORD dwStreamIdentifier, IMFAttributes** ppAttributes) override;
    STDMETHODIMP SetD3DManager(IUnknown* pManager) override;

    // IMFGetService
    STDMETHODIMP GetService(REFGUID guidService, REFIID riid, LPVOID* ppvObject) override;

    // IKsControl
    STDMETHODIMP KsProperty(void*, ULONG, void*, ULONG, ULONG*) override;
    STDMETHODIMP KsMethod(void*, ULONG, void*, ULONG, ULONG*) override;
    STDMETHODIMP KsEvent(void*, ULONG, void*, ULONG, ULONG*) override;

private:
    enum class State { Stopped, Started, Shutdown };
    HRESULT CheckShutdown() const { return _state == State::Shutdown ? MF_E_SHUTDOWN : S_OK; }

    LONG    _refCount = 1;
    CritSec _lock;
    State   _state = State::Stopped;
    bool    _streamNotified = false;

    ComPtr<IMFMediaEventQueue>        _queue;
    ComPtr<IMFAttributes>             _attributes;
    ComPtr<MediaStream>               _stream;
    ComPtr<IMFPresentationDescriptor> _pd;
};

} // namespace ps3vcam
