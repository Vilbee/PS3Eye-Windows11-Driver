#include "VCamSource.h"

#include <cstdarg>
#include <cstdio>
#include <vector>

namespace ps3vcam {

void VCamLog(const wchar_t* fmt, ...) {
    wchar_t buf[512];
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(buf, sizeof(buf) / sizeof(buf[0]), _TRUNCATE, fmt, args);
    va_end(args);

    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t line[640];
    _snwprintf_s(line, sizeof(line) / sizeof(line[0]), _TRUNCATE,
                 L"[%02u:%02u:%02u.%03u pid=%lu] PS3EyeVCam: %s\r\n",
                 st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                 GetCurrentProcessId(), buf);
    OutputDebugStringW(line);

    HANDLE hf = CreateFileW(kLogFilePath, FILE_APPEND_DATA,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf != INVALID_HANDLE_VALUE) {
        char utf8[768];
        int n = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, sizeof(utf8), nullptr, nullptr);
        if (n > 1) {
            DWORD written = 0;
            WriteFile(hf, utf8, static_cast<DWORD>(n - 1), &written, nullptr);
        }
        CloseHandle(hf);
    }
}

// ===========================================================================
// MediaStream
// ===========================================================================

MediaStream::MediaStream(MediaSource* parent) : _parent(parent) {
    DllAddRef();
}

MediaStream::~MediaStream() {
    _camera.Stop();
}

HRESULT MediaStream::Initialize() {
    const PreferredMode pref = LoadPreferredMode();
    _width = pref.width;
    _height = pref.height;
    _fps = pref.fps;
    _subtype = MFVideoFormat_NV12;
    _frameBytes = Nv12Bytes(_width, _height);
    _frameDuration = static_cast<LONGLONG>(10000000ull / _fps);

    _stagingYuy2.reset(new (std::nothrow) uint8_t[Yuy2Bytes(_width, _height)]);
    if (!_stagingYuy2)
        return E_OUTOFMEMORY;
    FillBlackYuy2(_stagingYuy2.get(), _width, _height);

    HRESULT hr = MFCreateEventQueue(&_queue);
    if (FAILED(hr)) return hr;

    hr = MFCreateAttributes(&_attributes, 4);
    if (FAILED(hr)) return hr;
    _attributes->SetGUID(kMF_DEVICESTREAM_STREAM_CATEGORY, kPINNAME_VIDEO_CAPTURE);
    _attributes->SetUINT32(kMF_DEVICESTREAM_STREAM_ID, 0);
    _attributes->SetUINT32(kMF_DEVICESTREAM_FRAMESERVER_SHARED, 1);
    _attributes->SetUINT32(kMF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, kFrameSourceTypeColor);

    struct Mode { uint32_t w; uint32_t h; uint32_t fps; };
    static const Mode kAllModes[] = {
        { 640, 480,  75 },
        { 640, 480,  60 },
        { 640, 480,  50 },
        { 640, 480,  40 },
        { 640, 480,  30 },
        { 320, 240, 187 },
        { 320, 240, 150 },
        { 320, 240, 125 },
        { 320, 240, 100 },
        { 320, 240,  90 },
        { 320, 240,  75 },
        { 320, 240,  60 },
        { 320, 240,  30 },
    };

    // Put the user's preferred mode first so apps opening "Default" pick it automatically.
    std::vector<Mode> orderedModes;
    orderedModes.push_back(Mode{ pref.width, pref.height, pref.fps });
    for (const auto& m : kAllModes) {
        if (m.w == pref.width && m.h == pref.height && m.fps == pref.fps)
            continue;
        orderedModes.push_back(m);
    }

    std::vector<ComPtr<IMFMediaType>> typesList;
    ComPtr<IMFMediaType> defaultType;

    for (const auto& m : orderedModes) {
        const GUID subtypes[] = { MFVideoFormat_NV12, MFVideoFormat_YUY2 };
        for (const auto& st : subtypes) {
            ComPtr<IMFMediaType> mt;
            if (SUCCEEDED(CreateMediaType(m.w, m.h, m.fps, st, &mt))) {
                if (!defaultType && m.w == pref.width && m.h == pref.height &&
                    m.fps == pref.fps && st == MFVideoFormat_NV12)
                    defaultType = mt;
                typesList.push_back(mt);
            }
        }
    }

    if (typesList.empty())
        return E_FAIL;
    if (!defaultType)
        defaultType = typesList[0];

    std::vector<IMFMediaType*> rawTypes;
    rawTypes.reserve(typesList.size());
    for (const auto& mt : typesList)
        rawTypes.push_back(mt.Get());

    hr = MFCreateStreamDescriptor(0, static_cast<DWORD>(rawTypes.size()), rawTypes.data(), &_descriptor);
    if (FAILED(hr)) return hr;

    ComPtr<IMFMediaTypeHandler> handler;
    hr = _descriptor->GetMediaTypeHandler(&handler);
    if (FAILED(hr)) return hr;
    hr = handler->SetCurrentMediaType(defaultType.Get());
    if (FAILED(hr)) return hr;

    _parentRef = static_cast<IMFMediaSourceEx*>(_parent);
    VCamLog(L"MediaStream initialized (%zu media types advertised)", typesList.size());
    return S_OK;
}

HRESULT MediaStream::CreateMediaType(uint32_t width, uint32_t height, uint32_t fps,
                                     GUID subtype, IMFMediaType** ppType) {
    ComPtr<IMFMediaType> mt;
    HRESULT hr = MFCreateMediaType(&mt);
    if (FAILED(hr)) return hr;

    mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    mt->SetGUID(MF_MT_SUBTYPE, subtype);
    MFSetAttributeSize(mt.Get(), MF_MT_FRAME_SIZE, width, height);
    MFSetAttributeRatio(mt.Get(), MF_MT_FRAME_RATE, fps, 1);
    MFSetAttributeRatio(mt.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    mt->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    mt->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    mt->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);

    if (subtype == MFVideoFormat_NV12) {
        mt->SetUINT32(MF_MT_DEFAULT_STRIDE, width);
        mt->SetUINT32(MF_MT_SAMPLE_SIZE, Nv12Bytes(width, height));
    } else if (subtype == MFVideoFormat_YUY2) {
        mt->SetUINT32(MF_MT_DEFAULT_STRIDE, width * 2);
        mt->SetUINT32(MF_MT_SAMPLE_SIZE, Yuy2Bytes(width, height));
    }

    *ppType = mt.Detach();
    return S_OK;
}

HRESULT MediaStream::Start(const PROPVARIANT* startPosition) {
    AutoLock deliverLock(_deliverLock);
    AutoLock lock(_lock);
    if (_shutdown)
        return MF_E_SHUTDOWN;

    uint32_t width = _width, height = _height, fpsNum = _fps, fpsDen = 1;
    GUID subtype = _subtype;

    ComPtr<IMFMediaTypeHandler> handler;
    ComPtr<IMFMediaType> currentType;
    if (SUCCEEDED(_descriptor->GetMediaTypeHandler(&handler)) &&
        SUCCEEDED(handler->GetCurrentMediaType(&currentType))) {
        if (FAILED(MFGetAttributeSize(currentType.Get(), MF_MT_FRAME_SIZE, &width, &height)) ||
            FAILED(MFGetAttributeRatio(currentType.Get(), MF_MT_FRAME_RATE, &fpsNum, &fpsDen)) ||
            FAILED(currentType->GetGUID(MF_MT_SUBTYPE, &subtype)))
            return MF_E_INVALIDMEDIATYPE;
    }

    if ((width != 640 || height != 480) && (width != 320 || height != 240))
        return MF_E_INVALIDMEDIATYPE;
    if (fpsDen == 0 || fpsNum == 0)
        return MF_E_INVALIDMEDIATYPE;
    if (subtype != MFVideoFormat_NV12 && subtype != MFVideoFormat_YUY2)
        return MF_E_INVALIDMEDIATYPE;

    const uint32_t fps = fpsNum / fpsDen;
    std::shared_ptr<uint8_t[]> staging(new (std::nothrow) uint8_t[Yuy2Bytes(width, height)]);
    if (!staging)
        return E_OUTOFMEMORY;
    FillBlackYuy2(staging.get(), width, height);

    _width = width;
    _height = height;
    _fps = fps;
    _subtype = subtype;
    _frameBytes = (subtype == MFVideoFormat_YUY2) ? Yuy2Bytes(width, height) : Nv12Bytes(width, height);
    _frameDuration = static_cast<LONGLONG>(10000000ull * fpsDen / fpsNum);
    _stagingYuy2 = std::move(staging);
    _lastFrameSeq = 0;
    _deliveredCount = 0;
    _nextReconnectTick = 0;
    _nextSettingsCheckTick = GetTickCount64() + 120;
    ++_generation;
    _state = MF_STREAM_STATE_RUNNING;

    // On-demand hardware bring-up with latest saved settings!
    _settings = LoadPersistedSettings();
    _settingsGen = LoadSettingsGeneration();
    if (_camera.Start(_width, _height, static_cast<uint16_t>(_fps), _settings)) {
        VCamLog(L"Stream START -> PS3 Eye OPENED %ux%u @ %uHz (actual %uHz, YUY2=%d, AutoGain=%d, Gain=%u, Exp=%u)",
                _width, _height, _fps, _camera.ActualFps(), subtype == MFVideoFormat_YUY2 ? 1 : 0,
                _settings.autoGain ? 1 : 0, _settings.gain, _settings.exposure);
    } else {
        VCamLog(L"Stream START -> PS3 Eye open FAILED (err=%lu), will retry while delivering black",
                _camera.LastError());
        _nextReconnectTick = GetTickCount64() + 1500;
    }

    return _queue->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, startPosition);
}

HRESULT MediaStream::Stop() {
    AutoLock deliverLock(_deliverLock);
    AutoLock lock(_lock);
    if (_shutdown)
        return MF_E_SHUTDOWN;
    _state = MF_STREAM_STATE_STOPPED;
    ++_generation;
    const uint64_t delivered = _deliveredCount;
    const uint64_t dropped = _camera.FramesDropped();
    _camera.Stop(); // Immediately turn off LED and close WinUSB!
    VCamLog(L"Stream STOP -> PS3 Eye CLOSED (delivered=%llu, usbDropped=%llu)", delivered, dropped);
    return _queue->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, nullptr);
}

HRESULT MediaStream::Shutdown() {
    {
        AutoLock lock(_lock);
        if (_shutdown)
            return S_OK;
        _shutdown = true;
        ++_generation;
        _state = MF_STREAM_STATE_STOPPED;
    }
    _camera.Stop();

    AutoLock deliverLock(_deliverLock);
    AutoLock lock(_lock);
    if (_queue)
        _queue->Shutdown();
    _descriptor.Reset();
    _attributes.Reset();
    _parentRef.Reset();
    _parent = nullptr;
    VCamLog(L"Stream SHUTDOWN -> PS3 Eye released");
    return S_OK;
}

STDMETHODIMP MediaStream::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == IID_IUnknown || riid == kIID_IMFMediaStream2 ||
        riid == IID_IMFMediaStream || riid == IID_IMFMediaEventGenerator)
        *ppv = static_cast<IMFMediaStream2_Min*>(this);
    else if (riid == kIID_IKsControl)
        *ppv = static_cast<IKsControl_Min*>(this);
    else
        return E_NOINTERFACE;
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) MediaStream::AddRef() {
    return InterlockedIncrement(&_refCount);
}

STDMETHODIMP_(ULONG) MediaStream::Release() {
    const ULONG ref = InterlockedDecrement(&_refCount);
    if (ref == 0) {
        delete this;
        DllRelease();
    }
    return ref;
}

STDMETHODIMP MediaStream::BeginGetEvent(IMFAsyncCallback* pCallback, IUnknown* punkState) {
    AutoLock lock(_lock);
    if (_shutdown) return MF_E_SHUTDOWN;
    return _queue->BeginGetEvent(pCallback, punkState);
}

STDMETHODIMP MediaStream::EndGetEvent(IMFAsyncResult* pResult, IMFMediaEvent** ppEvent) {
    AutoLock lock(_lock);
    if (_shutdown) return MF_E_SHUTDOWN;
    return _queue->EndGetEvent(pResult, ppEvent);
}

STDMETHODIMP MediaStream::GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) {
    ComPtr<IMFMediaEventQueue> queue;
    {
        AutoLock lock(_lock);
        if (_shutdown) return MF_E_SHUTDOWN;
        queue = _queue;
    }
    return queue->GetEvent(dwFlags, ppEvent);
}

STDMETHODIMP MediaStream::QueueEvent(MediaEventType met, REFGUID guidExtendedType,
                                     HRESULT hrStatus, const PROPVARIANT* pvValue) {
    AutoLock lock(_lock);
    if (_shutdown) return MF_E_SHUTDOWN;
    return _queue->QueueEventParamVar(met, guidExtendedType, hrStatus, pvValue);
}

STDMETHODIMP MediaStream::GetMediaSource(IMFMediaSource** ppMediaSource) {
    if (!ppMediaSource) return E_POINTER;
    AutoLock lock(_lock);
    if (_shutdown || !_parentRef) return MF_E_SHUTDOWN;
    *ppMediaSource = _parentRef.Get();
    (*ppMediaSource)->AddRef();
    return S_OK;
}

STDMETHODIMP MediaStream::GetStreamDescriptor(IMFStreamDescriptor** ppStreamDescriptor) {
    if (!ppStreamDescriptor) return E_POINTER;
    AutoLock lock(_lock);
    if (_shutdown) return MF_E_SHUTDOWN;
    *ppStreamDescriptor = _descriptor.Get();
    (*ppStreamDescriptor)->AddRef();
    return S_OK;
}

STDMETHODIMP MediaStream::RequestSample(IUnknown* pToken) {
    uint64_t generation = 0;
    {
        AutoLock lock(_lock);
        if (_shutdown) return MF_E_SHUTDOWN;
        if (_state != MF_STREAM_STATE_RUNNING) return MF_E_MEDIA_SOURCE_WRONGSTATE;
        generation = _generation;
    }
    return DeliverSample(pToken, generation);
}

HRESULT MediaStream::DeliverSample(IUnknown* token, uint64_t generation) {
    AutoLock deliverLock(_deliverLock);

    GUID subtype;
    uint32_t width, height, fps, frameBytes;
    LONGLONG frameDuration;
    std::shared_ptr<uint8_t[]> staging;
    {
        AutoLock lock(_lock);
        if (_shutdown) return MF_E_SHUTDOWN;
        if (_state != MF_STREAM_STATE_RUNNING || _generation != generation)
            return MF_E_MEDIA_SOURCE_WRONGSTATE;
        subtype       = _subtype;
        width         = _width;
        height        = _height;
        fps           = _fps;
        frameBytes    = _frameBytes;
        frameDuration = _frameDuration;
        staging       = _stagingYuy2;
    }

    const ULONGLONG nowTick = GetTickCount64();

    // Hot-reload settings if PS3EyeSettings.exe changed sliders while streaming!
    if (nowTick >= _nextSettingsCheckTick) {
        _nextSettingsCheckTick = nowTick + 120;
        const DWORD gen = LoadSettingsGeneration();
        if (gen != _settingsGen) {
            _settingsGen = gen;
            _settings = LoadPersistedSettings();
            if (_camera.IsRunning()) {
                _camera.ApplySettings(_settings);
            }
        }
    }

    const uint32_t periodMs = static_cast<uint32_t>(frameDuration / 10000);
    // Give the very first frame extra time (~350ms) so clients never see an initial black frame.
    const uint32_t waitTimeoutMs = (_lastFrameSeq == 0) ? 350u : (periodMs * 2 + 40);

    if (!_camera.IsRunning()) {
        if (nowTick >= _nextReconnectTick) {
            _nextReconnectTick = nowTick + 1500;
            _settings = LoadPersistedSettings();
            _settingsGen = LoadSettingsGeneration();
            if (_camera.Start(width, height, static_cast<uint16_t>(fps), _settings)) {
                _lastFrameSeq = 0;
                VCamLog(L"PS3 Eye reconnected (%ux%u @ %uHz)", width, height, _camera.ActualFps());
            }
        }
        if (!_camera.IsRunning()) {
            Sleep(periodMs > 1 ? periodMs : 16);
        }
    }

    if (_camera.IsRunning()) {
        uint64_t newSeq = _lastFrameSeq;
        if (_camera.GetNextFrameYuy2(staging.get(), width, height, _lastFrameSeq, newSeq, waitTimeoutMs)) {
            if (_lastFrameSeq == 0) {
                unsigned long long sumY = 0;
                const size_t px = static_cast<size_t>(width) * height;
                for (size_t i = 0; i < px; ++i) sumY += staging.get()[i * 2];
                VCamLog(L"First live frame delivered (seq=%llu, meanY=%llu)", newSeq, sumY / px);
            }
            _lastFrameSeq = newSeq;
        }
    }

    ComPtr<IMFSample> sample;
    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = MFCreateSample(&sample);
    if (SUCCEEDED(hr)) hr = MFCreateMemoryBuffer(frameBytes, &buffer);
    if (SUCCEEDED(hr)) {
        BYTE* data = nullptr;
        DWORD maxLen = 0;
        hr = buffer->Lock(&data, &maxLen, nullptr);
        if (SUCCEEDED(hr)) {
            if (subtype == MFVideoFormat_YUY2) {
                memcpy(data, staging.get(), frameBytes);
            } else {
                Yuy2ToNv12(staging.get(), data, width, height);
            }
            buffer->Unlock();
            buffer->SetCurrentLength(frameBytes);
        }
    }
    if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer.Get());
    if (SUCCEEDED(hr)) hr = sample->SetSampleDuration(frameDuration);
    if (SUCCEEDED(hr) && token)
        hr = sample->SetUnknown(MFSampleExtension_Token, token);

    if (SUCCEEDED(hr)) {
        AutoLock lock(_lock);
        if (_shutdown) return MF_E_SHUTDOWN;
        if (_state != MF_STREAM_STATE_RUNNING || _generation != generation)
            return MF_E_MEDIA_SOURCE_WRONGSTATE;
        const LONGLONG now = MFGetSystemTime();
        _lastTimestamp = now > _lastTimestamp ? now : _lastTimestamp + 1;
        hr = sample->SetSampleTime(_lastTimestamp);
        if (FAILED(hr)) return hr;
        hr = _queue->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, sample.Get());
        if (SUCCEEDED(hr)) ++_deliveredCount;
    }
    return hr;
}

STDMETHODIMP MediaStream::SetStreamState(MF_STREAM_STATE_Min value) {
    switch (value) {
        case MF_STREAM_STATE_RUNNING: {
            PROPVARIANT empty;
            PropVariantInit(&empty);
            return Start(&empty);
        }
        case MF_STREAM_STATE_STOPPED:
            return Stop();
        default:
            return MF_E_INVALID_STATE_TRANSITION;
    }
}

STDMETHODIMP MediaStream::GetStreamState(MF_STREAM_STATE_Min* value) {
    if (!value) return E_POINTER;
    AutoLock lock(_lock);
    if (_shutdown) return MF_E_SHUTDOWN;
    *value = _state;
    return S_OK;
}

// Return ERROR_SET_NOT_FOUND so Windows/DirectShow apps never overwrite our
// PS3 Eye Exposure/Gain controls to 0; controls are managed cleanly via
// PS3EyeSettings.exe with live registry hot-reload.
STDMETHODIMP MediaStream::KsProperty(void*, ULONG, void*, ULONG, ULONG* br) {
    if (br) *br = 0;
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

STDMETHODIMP MediaStream::KsMethod(void*, ULONG, void*, ULONG, ULONG* br) {
    if (br) *br = 0;
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

STDMETHODIMP MediaStream::KsEvent(void*, ULONG, void*, ULONG, ULONG* br) {
    if (br) *br = 0;
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

// ===========================================================================
// MediaSource
// ===========================================================================

MediaSource::MediaSource() {
    DllAddRef();
}

MediaSource::~MediaSource() {
    Shutdown();
}

HRESULT MediaSource::Initialize(IMFAttributes* activationAttributes) {
    HRESULT hr = MFCreateEventQueue(&_queue);
    if (FAILED(hr)) return hr;

    hr = MFCreateAttributes(&_attributes, 2);
    if (FAILED(hr)) return hr;
    if (activationAttributes)
        activationAttributes->CopyAllItems(_attributes.Get());

    _stream.Attach(new (std::nothrow) MediaStream(this));
    if (!_stream) return E_OUTOFMEMORY;
    hr = _stream->Initialize();
    if (FAILED(hr)) { Shutdown(); return hr; }

    IMFStreamDescriptor* descriptors[] = { _stream->Descriptor() };
    hr = MFCreatePresentationDescriptor(1, descriptors, &_pd);
    if (FAILED(hr)) { Shutdown(); return hr; }
    hr = _pd->SelectStream(0);
    if (FAILED(hr)) { Shutdown(); return hr; }

    VCamLog(L"MediaSource initialized");
    return S_OK;
}

STDMETHODIMP MediaSource::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == IID_IUnknown || riid == IID_IMFMediaSourceEx ||
        riid == IID_IMFMediaSource || riid == IID_IMFMediaEventGenerator)
        *ppv = static_cast<IMFMediaSourceEx*>(this);
    else if (riid == IID_IMFGetService)
        *ppv = static_cast<IMFGetService*>(this);
    else if (riid == kIID_IKsControl)
        *ppv = static_cast<IKsControl_Min*>(this);
    else
        return E_NOINTERFACE;
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) MediaSource::AddRef() {
    return InterlockedIncrement(&_refCount);
}

STDMETHODIMP_(ULONG) MediaSource::Release() {
    const ULONG ref = InterlockedDecrement(&_refCount);
    if (ref == 0) {
        delete this;
        DllRelease();
    }
    return ref;
}

STDMETHODIMP MediaSource::BeginGetEvent(IMFAsyncCallback* pCallback, IUnknown* punkState) {
    AutoLock lock(_lock);
    HRESULT hr = CheckShutdown();
    if (FAILED(hr)) return hr;
    return _queue->BeginGetEvent(pCallback, punkState);
}

STDMETHODIMP MediaSource::EndGetEvent(IMFAsyncResult* pResult, IMFMediaEvent** ppEvent) {
    AutoLock lock(_lock);
    HRESULT hr = CheckShutdown();
    if (FAILED(hr)) return hr;
    return _queue->EndGetEvent(pResult, ppEvent);
}

STDMETHODIMP MediaSource::GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) {
    ComPtr<IMFMediaEventQueue> queue;
    {
        AutoLock lock(_lock);
        HRESULT hr = CheckShutdown();
        if (FAILED(hr)) return hr;
        queue = _queue;
    }
    return queue->GetEvent(dwFlags, ppEvent);
}

STDMETHODIMP MediaSource::QueueEvent(MediaEventType met, REFGUID guidExtendedType,
                                     HRESULT hrStatus, const PROPVARIANT* pvValue) {
    AutoLock lock(_lock);
    HRESULT hr = CheckShutdown();
    if (FAILED(hr)) return hr;
    return _queue->QueueEventParamVar(met, guidExtendedType, hrStatus, pvValue);
}

STDMETHODIMP MediaSource::CreatePresentationDescriptor(IMFPresentationDescriptor** ppPD) {
    if (!ppPD) return E_POINTER;
    AutoLock lock(_lock);
    HRESULT hr = CheckShutdown();
    if (FAILED(hr)) return hr;
    return _pd->Clone(ppPD);
}

STDMETHODIMP MediaSource::GetCharacteristics(DWORD* pdwCharacteristics) {
    if (!pdwCharacteristics) return E_POINTER;
    AutoLock lock(_lock);
    HRESULT hr = CheckShutdown();
    if (FAILED(hr)) return hr;
    *pdwCharacteristics = MFMEDIASOURCE_IS_LIVE;
    return S_OK;
}

STDMETHODIMP MediaSource::Pause() {
    return MF_E_INVALID_STATE_TRANSITION;
}

STDMETHODIMP MediaSource::Start(IMFPresentationDescriptor* pPD, const GUID* pguidTimeFormat,
                                const PROPVARIANT* pvarStartPosition) {
    if (pguidTimeFormat && *pguidTimeFormat != GUID_NULL)
        return MF_E_UNSUPPORTED_TIME_FORMAT;

    ComPtr<MediaStream> stream;
    bool firstStart = false;
    {
        AutoLock lock(_lock);
        HRESULT hr = CheckShutdown();
        if (FAILED(hr)) return hr;
        if (!pPD) return E_INVALIDARG;

        DWORD count = 0;
        hr = pPD->GetStreamDescriptorCount(&count);
        if (FAILED(hr) || count != 1)
            return MF_E_UNSUPPORTED_REPRESENTATION;

        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> sd;
        hr = pPD->GetStreamDescriptorByIndex(0, &selected, &sd);
        if (FAILED(hr) || !selected)
            return MF_E_UNSUPPORTED_REPRESENTATION;

        firstStart = !_streamNotified;
        _streamNotified = true;
        _state = State::Started;
        stream = _stream;

        hr = _queue->QueueEventParamUnk(firstStart ? MENewStream : MEUpdatedStream,
                                        GUID_NULL, S_OK,
                                        static_cast<IMFMediaStream2_Min*>(stream.Get()));
        if (FAILED(hr)) return hr;
    }

    HRESULT hr = stream->Start(pvarStartPosition);
    if (FAILED(hr)) return hr;

    {
        AutoLock lock(_lock);
        hr = CheckShutdown();
        if (FAILED(hr)) return hr;
        hr = _queue->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, pvarStartPosition);
    }
    return hr;
}

STDMETHODIMP MediaSource::Stop() {
    ComPtr<MediaStream> stream;
    {
        AutoLock lock(_lock);
        HRESULT hr = CheckShutdown();
        if (FAILED(hr)) return hr;
        _state = State::Stopped;
        stream = _stream;
    }

    if (stream)
        stream->Stop();

    AutoLock lock(_lock);
    HRESULT hr = CheckShutdown();
    if (FAILED(hr)) return hr;
    return _queue->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, nullptr);
}

STDMETHODIMP MediaSource::Shutdown() {
    ComPtr<MediaStream> stream;
    {
        AutoLock lock(_lock);
        if (_state == State::Shutdown)
            return MF_E_SHUTDOWN;
        _state = State::Shutdown;
        stream = _stream;
        _stream.Reset();
        if (_queue)
            _queue->Shutdown();
        _pd.Reset();
        _attributes.Reset();
    }
    if (stream)
        stream->Shutdown();
    VCamLog(L"MediaSource shutdown");
    return S_OK;
}

STDMETHODIMP MediaSource::GetSourceAttributes(IMFAttributes** ppAttributes) {
    if (!ppAttributes) return E_POINTER;
    AutoLock lock(_lock);
    HRESULT hr = CheckShutdown();
    if (FAILED(hr)) return hr;
    *ppAttributes = _attributes.Get();
    (*ppAttributes)->AddRef();
    return S_OK;
}

STDMETHODIMP MediaSource::GetStreamAttributes(DWORD dwStreamIdentifier, IMFAttributes** ppAttributes) {
    if (!ppAttributes) return E_POINTER;
    AutoLock lock(_lock);
    HRESULT hr = CheckShutdown();
    if (FAILED(hr)) return hr;
    if (dwStreamIdentifier != 0 || !_stream) return MF_E_INVALIDSTREAMNUMBER;
    *ppAttributes = _stream->Attributes();
    (*ppAttributes)->AddRef();
    return S_OK;
}

STDMETHODIMP MediaSource::SetD3DManager(IUnknown*) {
    return S_OK;
}

STDMETHODIMP MediaSource::GetService(REFGUID, REFIID, LPVOID* ppvObject) {
    if (ppvObject) *ppvObject = nullptr;
    return MF_E_UNSUPPORTED_SERVICE;
}

STDMETHODIMP MediaSource::KsProperty(void*, ULONG, void*, ULONG, ULONG* br) {
    if (br) *br = 0;
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

STDMETHODIMP MediaSource::KsMethod(void*, ULONG, void*, ULONG, ULONG* br) {
    if (br) *br = 0;
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

STDMETHODIMP MediaSource::KsEvent(void*, ULONG, void*, ULONG, ULONG* br) {
    if (br) *br = 0;
    return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
}

} // namespace ps3vcam
