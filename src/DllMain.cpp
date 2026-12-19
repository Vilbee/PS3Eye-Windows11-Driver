#include "VCamSource.h"
#include <cstdio>
#include <new>

using namespace ps3vcam;

static HMODULE g_module = nullptr;
static volatile LONG g_objectCount = 0;

namespace ps3vcam {
void DllAddRef()  { InterlockedIncrement(&g_objectCount); }
void DllRelease() { InterlockedDecrement(&g_objectCount); }
}

class Activator final : public IMFActivate {
public:
    static HRESULT CreateInstance(REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        auto* act = new (std::nothrow) Activator();
        if (!act) return E_OUTOFMEMORY;
        HRESULT hr = act->Initialize();
        if (SUCCEEDED(hr))
            hr = act->QueryInterface(riid, ppv);
        act->Release();
        return hr;
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_IUnknown || riid == IID_IMFActivate || riid == IID_IMFAttributes)
            *ppv = static_cast<IMFActivate*>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&_refCount); }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG ref = InterlockedDecrement(&_refCount);
        if (ref == 0) {
            delete this;
            DllRelease();
        }
        return ref;
    }

    STDMETHODIMP ActivateObject(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        AutoLock lock(_lock);
        ComPtr<MediaSource> source;
        source.Attach(new (std::nothrow) MediaSource());
        if (!source) return E_OUTOFMEMORY;
        HRESULT hr = source->Initialize(_attributes.Get());
        if (FAILED(hr)) {
            VCamLog(L"Activator: MediaSource::Initialize failed 0x%08X", hr);
            return hr;
        }
        hr = source.CopyTo(riid, ppv);
        if (FAILED(hr)) {
            source->Shutdown();
            return hr;
        }
        _source = source;
        return S_OK;
    }

    STDMETHODIMP ShutdownObject() override {
        AutoLock lock(_lock);
        if (_source) {
            _source->Shutdown();
            _source.Reset();
        }
        return S_OK;
    }

    STDMETHODIMP DetachObject() override {
        AutoLock lock(_lock);
        _source.Reset();
        return S_OK;
    }

    // IMFAttributes forwarding
    STDMETHODIMP GetItem(REFGUID k, PROPVARIANT* v) override { return _attributes->GetItem(k, v); }
    STDMETHODIMP GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE* t) override { return _attributes->GetItemType(k, t); }
    STDMETHODIMP CompareItem(REFGUID k, REFPROPVARIANT v, BOOL* r) override { return _attributes->CompareItem(k, v, r); }
    STDMETHODIMP Compare(IMFAttributes* a, MF_ATTRIBUTES_MATCH_TYPE t, BOOL* r) override { return _attributes->Compare(a, t, r); }
    STDMETHODIMP GetUINT32(REFGUID k, UINT32* v) override { return _attributes->GetUINT32(k, v); }
    STDMETHODIMP GetUINT64(REFGUID k, UINT64* v) override { return _attributes->GetUINT64(k, v); }
    STDMETHODIMP GetDouble(REFGUID k, double* v) override { return _attributes->GetDouble(k, v); }
    STDMETHODIMP GetGUID(REFGUID k, GUID* v) override { return _attributes->GetGUID(k, v); }
    STDMETHODIMP GetStringLength(REFGUID k, UINT32* l) override { return _attributes->GetStringLength(k, l); }
    STDMETHODIMP GetString(REFGUID k, LPWSTR v, UINT32 s, UINT32* l) override { return _attributes->GetString(k, v, s, l); }
    STDMETHODIMP GetAllocatedString(REFGUID k, LPWSTR* v, UINT32* l) override { return _attributes->GetAllocatedString(k, v, l); }
    STDMETHODIMP GetBlobSize(REFGUID k, UINT32* s) override { return _attributes->GetBlobSize(k, s); }
    STDMETHODIMP GetBlob(REFGUID k, UINT8* b, UINT32 s, UINT32* bs) override { return _attributes->GetBlob(k, b, s, bs); }
    STDMETHODIMP GetAllocatedBlob(REFGUID k, UINT8** b, UINT32* s) override { return _attributes->GetAllocatedBlob(k, b, s); }
    STDMETHODIMP GetUnknown(REFGUID k, REFIID riid, LPVOID* v) override { return _attributes->GetUnknown(k, riid, v); }
    STDMETHODIMP SetItem(REFGUID k, REFPROPVARIANT v) override { return _attributes->SetItem(k, v); }
    STDMETHODIMP DeleteItem(REFGUID k) override { return _attributes->DeleteItem(k); }
    STDMETHODIMP DeleteAllItems() override { return _attributes->DeleteAllItems(); }
    STDMETHODIMP SetUINT32(REFGUID k, UINT32 v) override { return _attributes->SetUINT32(k, v); }
    STDMETHODIMP SetUINT64(REFGUID k, UINT64 v) override { return _attributes->SetUINT64(k, v); }
    STDMETHODIMP SetDouble(REFGUID k, double v) override { return _attributes->SetDouble(k, v); }
    STDMETHODIMP SetGUID(REFGUID k, REFGUID v) override { return _attributes->SetGUID(k, v); }
    STDMETHODIMP SetString(REFGUID k, LPCWSTR v) override { return _attributes->SetString(k, v); }
    STDMETHODIMP SetBlob(REFGUID k, const UINT8* b, UINT32 s) override { return _attributes->SetBlob(k, b, s); }
    STDMETHODIMP SetUnknown(REFGUID k, IUnknown* u) override { return _attributes->SetUnknown(k, u); }
    STDMETHODIMP LockStore() override { return _attributes->LockStore(); }
    STDMETHODIMP UnlockStore() override { return _attributes->UnlockStore(); }
    STDMETHODIMP GetCount(UINT32* c) override { return _attributes->GetCount(c); }
    STDMETHODIMP GetItemByIndex(UINT32 i, GUID* k, PROPVARIANT* v) override { return _attributes->GetItemByIndex(i, k, v); }
    STDMETHODIMP CopyAllItems(IMFAttributes* dest) override { return _attributes->CopyAllItems(dest); }

private:
    Activator() { DllAddRef(); }
    ~Activator() = default;
    HRESULT Initialize() { return MFCreateAttributes(&_attributes, 4); }

    LONG    _refCount = 1;
    CritSec _lock;
    ComPtr<IMFAttributes> _attributes;
    ComPtr<MediaSource>   _source;
};

class ClassFactory final : public IClassFactory {
public:
    ClassFactory() { DllAddRef(); }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_IUnknown || riid == IID_IClassFactory)
            *ppv = static_cast<IClassFactory*>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&_refCount); }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG ref = InterlockedDecrement(&_refCount);
        if (ref == 0) {
            delete this;
            DllRelease();
        }
        return ref;
    }

    STDMETHODIMP CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppv) override {
        if (pUnkOuter) return CLASS_E_NOAGGREGATION;
        return Activator::CreateInstance(riid, ppv);
    }

    STDMETHODIMP LockServer(BOOL fLock) override {
        if (fLock) DllAddRef(); else DllRelease();
        return S_OK;
    }

private:
    ~ClassFactory() = default;
    LONG _refCount = 1;
};

extern "C" BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = hinst;
        DisableThreadLibraryCalls(hinst);
    }
    return TRUE;
}

STDAPI DllCanUnloadNow() {
    return g_objectCount == 0 ? S_OK : S_FALSE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
    if (!IsEqualCLSID(rclsid, CLSID_PS3EyeOnDemandVCam) &&
        !IsEqualCLSID(rclsid, CLSID_PS3EyePortableVCam))
        return CLASS_E_CLASSNOTAVAILABLE;

    auto* factory = new (std::nothrow) ClassFactory();
    if (!factory) return E_OUTOFMEMORY;
    HRESULT hr = factory->QueryInterface(riid, ppv);
    factory->Release();
    return hr;
}

STDAPI DllRegisterServer() {
    wchar_t modulePath[MAX_PATH]{};
    if (GetModuleFileNameW(g_module, modulePath, MAX_PATH) == 0)
        return HRESULT_FROM_WIN32(GetLastError());

    wchar_t keyPath[128]{};
    swprintf_s(keyPath, L"Software\\Classes\\CLSID\\%s", kVCamClsidString);

    HKEY key = nullptr;
    LSTATUS st = RegCreateKeyExW(HKEY_LOCAL_MACHINE, keyPath, 0, nullptr, 0,
                                 KEY_WRITE, nullptr, &key, nullptr);
    if (st != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(st);

    const wchar_t desc[] = L"PS3 Eye On-Demand Virtual Camera Media Source";
    RegSetValueExW(key, nullptr, 0, REG_SZ,
                   reinterpret_cast<const BYTE*>(desc), sizeof(desc));

    HKEY inproc = nullptr;
    st = RegCreateKeyExW(key, L"InprocServer32", 0, nullptr, 0,
                         KEY_WRITE, nullptr, &inproc, nullptr);
    if (st == ERROR_SUCCESS) {
        RegSetValueExW(inproc, nullptr, 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(modulePath),
                       static_cast<DWORD>((wcslen(modulePath) + 1) * sizeof(wchar_t)));
        const wchar_t threading[] = L"Both";
        RegSetValueExW(inproc, L"ThreadingModel", 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(threading), sizeof(threading));
        RegCloseKey(inproc);
    }
    RegCloseKey(key);
    return st == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(st);
}

STDAPI DllUnregisterServer() {
    wchar_t keyPath[128]{};
    swprintf_s(keyPath, L"Software\\Classes\\CLSID\\%s", kVCamClsidString);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, keyPath);
    return S_OK;
}
