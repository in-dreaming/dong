#include "video_provider_platform.hpp"

#if defined(_WIN32) && !defined(__wasm__)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <objbase.h>
#include <propvarutil.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfreadwrite.h>
#include <mferror.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dong::media {
namespace {

// Verified local GUID constants (zero mfuuid.lib / uuid.lib linker dependency).
static constexpr GUID kGuidMajorType =
    {0x48eba18e, 0xf8c9, 0x4687, {0xbf, 0x11, 0x0a, 0x74, 0xc9, 0xf9, 0x6a, 0x8f}};
static constexpr GUID kGuidSubtype =
    {0xf7e34c9a, 0x42e8, 0x4714, {0xb7, 0x4b, 0xcb, 0x29, 0xd7, 0x2c, 0x35, 0xe5}};
static constexpr GUID kGuidFrameSize =
    {0x1652c33d, 0xd6b2, 0x4012, {0xb8, 0x34, 0x72, 0x03, 0x08, 0x49, 0xa3, 0x7d}};
static constexpr GUID kGuidFrameRate =
    {0xc459a2e8, 0x3d2c, 0x4e44, {0xb1, 0x32, 0xfe, 0xe5, 0x15, 0x6c, 0x7b, 0xb0}};
static constexpr GUID kGuidYuvMatrix =
    {0x3e23d450, 0x2c75, 0x4d25, {0xa0, 0x0e, 0xb9, 0x16, 0x70, 0xd1, 0x23, 0x27}};
static constexpr GUID kGuidNominalRange =
    {0xc21b8ee5, 0xb956, 0x4071, {0x8d, 0xaf, 0x32, 0x5e, 0xdf, 0x5c, 0xab, 0x11}};
static constexpr GUID kGuidDefaultStride =
    {0x644b4e48, 0x1e02, 0x4516, {0xb0, 0xeb, 0xc0, 0x1c, 0xa9, 0xd4, 0x9a, 0xc6}};
static constexpr GUID kGuidGeometricAperture =
    {0x66758743, 0x7e5f, 0x400d, {0x98, 0x0a, 0xaa, 0x85, 0x96, 0xc8, 0x56, 0x96}};
static constexpr GUID kGuidMinDisplayAperture =
    {0xd7388766, 0x18fe, 0x48c6, {0xa1, 0x77, 0xee, 0x89, 0x48, 0x67, 0xc8, 0xc4}};
static constexpr GUID kGuidMediaTypeVideo =
    {0x73646976, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr GUID kGuidMediaTypeAudio =
    {0x73647561, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr GUID kGuidVideoFormatNV12 =
    {0x3231564e, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr GUID kGuidVideoFormatRGB32 =
    {0x00000016, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr GUID kGuidAudioFormatFloat =
    {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr GUID kGuidAudioFormatPcm =
    {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr GUID kGuidAudioNumChannels =
    {0x37e48bf5, 0x645e, 0x4c5b, {0x89, 0xde, 0xad, 0xa9, 0xe2, 0x9b, 0x69, 0x6a}};
static constexpr GUID kGuidAudioSamplesPerSec =
    {0x5faeeae7, 0x0290, 0x4c31, {0x9e, 0x8a, 0xc5, 0x34, 0xf6, 0x8d, 0x9d, 0xba}};
static constexpr GUID kGuidAudioBitsPerSample =
    {0xf2deb57f, 0x40fa, 0x4764, {0xaa, 0x33, 0xed, 0x4f, 0x2d, 0x1f, 0xf6, 0x69}};
static constexpr GUID kGuidEnableVideoProc =
    {0xfb394f3d, 0xccf1, 0x42ee, {0xbb, 0xb3, 0xf9, 0xb8, 0x45, 0xd5, 0x68, 0x1d}};
static constexpr GUID kGuidEnableHardwareTransforms =
    {0xa634a91c, 0x822b, 0x41b9, {0xa4, 0x94, 0x4d, 0xe4, 0x64, 0x36, 0x12, 0xb0}};
static constexpr GUID kGuidPdDuration =
    {0x6c990d33, 0xbb8e, 0x477a, {0x85, 0x98, 0x0d, 0x5d, 0x96, 0xfc, 0xd8, 0x8a}};
static constexpr GUID kGuidBytestreamContentType =
    {0xfc358289, 0x3cb6, 0x460c, {0xa4, 0x24, 0xb6, 0x68, 0x12, 0x60, 0x37, 0x5a}};
static constexpr GUID kGuidIidIUnknown =
    {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static constexpr GUID kGuidIidIMFByteStream =
    {0xad4c1b00, 0x4bf7, 0x422f, {0x91, 0x75, 0x75, 0x66, 0x93, 0xd9, 0x13, 0x0d}};
static constexpr GUID kGuidIidIMFAttributes =
    {0x2cd2d921, 0xc447, 0x44a7, {0xa1, 0x3c, 0x4a, 0xda, 0xbf, 0xc2, 0x47, 0xe3}};
static constexpr GUID kGuidIidIMF2DBuffer =
    {0x7dc9d5f9, 0x9ed9, 0x44ec, {0x9b, 0xbf, 0x06, 0x00, 0xbb, 0x58, 0x9f, 0xbb}};
static constexpr GUID kGuidIidIMF2DBuffer2 =
    {0x33ae5ea6, 0x4316, 0x436f, {0x8d, 0xdd, 0xd7, 0x3d, 0x22, 0xf8, 0x29, 0xec}};
static constexpr GUID kGuidNull =
    {0x00000000, 0x0000, 0x0000, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}};

bool guidEq(const GUID& a, const GUID& b) noexcept {
    return std::memcmp(&a, &b, sizeof(GUID)) == 0;
}

using PFN_MFStartup = HRESULT(WINAPI*)(ULONG, DWORD);
using PFN_MFShutdown = HRESULT(WINAPI*)(void);
using PFN_MFCreateAttributes = HRESULT(WINAPI*)(IMFAttributes**, UINT32);
using PFN_MFCreateMediaType = HRESULT(WINAPI*)(IMFMediaType**);
using PFN_MFCreateAsyncResult = HRESULT(WINAPI*)(IUnknown*, IMFAsyncCallback*, IUnknown*, IMFAsyncResult**);
using PFN_MFInvokeCallback = HRESULT(WINAPI*)(IMFAsyncResult*);
using PFN_MFCreateDXGIDeviceManager = HRESULT(WINAPI*)(UINT*, IMFDXGIDeviceManager**);
using PFN_MFCreateSourceReaderFromURL =
    HRESULT(WINAPI*)(LPCWSTR, IMFAttributes*, IMFSourceReader**);
using PFN_MFCreateSourceReaderFromByteStream =
    HRESULT(WINAPI*)(IMFByteStream*, IMFAttributes*, IMFSourceReader**);
using PFN_CoInitializeEx = HRESULT(WINAPI*)(LPVOID, DWORD);
using PFN_CoUninitialize = void(WINAPI*)(void);
using PFN_PropVariantClear = HRESULT(WINAPI*)(PROPVARIANT*);

struct MfRuntime {
    HMODULE mod_mfplat = nullptr;
    HMODULE mod_mfreadwrite = nullptr;
    HMODULE mod_ole32 = nullptr;

    PFN_MFStartup fn_MFStartup = nullptr;
    PFN_MFShutdown fn_MFShutdown = nullptr;
    PFN_MFCreateAttributes fn_MFCreateAttributes = nullptr;
    PFN_MFCreateMediaType fn_MFCreateMediaType = nullptr;
    PFN_MFCreateAsyncResult fn_MFCreateAsyncResult = nullptr;
    PFN_MFInvokeCallback fn_MFInvokeCallback = nullptr;
    PFN_MFCreateDXGIDeviceManager fn_MFCreateDXGIDeviceManager = nullptr;
    PFN_MFCreateSourceReaderFromURL fn_MFCreateSourceReaderFromURL = nullptr;
    PFN_MFCreateSourceReaderFromByteStream fn_MFCreateSourceReaderFromByteStream = nullptr;
    PFN_CoInitializeEx fn_CoInitializeEx = nullptr;
    PFN_CoUninitialize fn_CoUninitialize = nullptr;
    PFN_PropVariantClear fn_PropVariantClear = nullptr;

    bool available = false;

    MfRuntime() {
        mod_ole32 = LoadLibraryW(L"ole32.dll");
        mod_mfplat = LoadLibraryW(L"mfplat.dll");
        mod_mfreadwrite = LoadLibraryW(L"mfreadwrite.dll");
        if (!mod_ole32 || !mod_mfplat || !mod_mfreadwrite) {
            return;
        }
        fn_CoInitializeEx = reinterpret_cast<PFN_CoInitializeEx>(
            GetProcAddress(mod_ole32, "CoInitializeEx"));
        fn_CoUninitialize = reinterpret_cast<PFN_CoUninitialize>(
            GetProcAddress(mod_ole32, "CoUninitialize"));
        fn_PropVariantClear = reinterpret_cast<PFN_PropVariantClear>(
            GetProcAddress(mod_ole32, "PropVariantClear"));
        fn_MFStartup = reinterpret_cast<PFN_MFStartup>(
            GetProcAddress(mod_mfplat, "MFStartup"));
        fn_MFShutdown = reinterpret_cast<PFN_MFShutdown>(
            GetProcAddress(mod_mfplat, "MFShutdown"));
        fn_MFCreateAttributes = reinterpret_cast<PFN_MFCreateAttributes>(
            GetProcAddress(mod_mfplat, "MFCreateAttributes"));
        fn_MFCreateMediaType = reinterpret_cast<PFN_MFCreateMediaType>(
            GetProcAddress(mod_mfplat, "MFCreateMediaType"));
        fn_MFCreateAsyncResult = reinterpret_cast<PFN_MFCreateAsyncResult>(
            GetProcAddress(mod_mfplat, "MFCreateAsyncResult"));
        fn_MFInvokeCallback = reinterpret_cast<PFN_MFInvokeCallback>(
            GetProcAddress(mod_mfplat, "MFInvokeCallback"));
        fn_MFCreateDXGIDeviceManager = reinterpret_cast<PFN_MFCreateDXGIDeviceManager>(
            GetProcAddress(mod_mfplat, "MFCreateDXGIDeviceManager"));
        fn_MFCreateSourceReaderFromURL = reinterpret_cast<PFN_MFCreateSourceReaderFromURL>(
            GetProcAddress(mod_mfreadwrite, "MFCreateSourceReaderFromURL"));
        fn_MFCreateSourceReaderFromByteStream = reinterpret_cast<PFN_MFCreateSourceReaderFromByteStream>(
            GetProcAddress(mod_mfreadwrite, "MFCreateSourceReaderFromByteStream"));

        if (!fn_CoInitializeEx || !fn_CoUninitialize || !fn_MFStartup ||
            !fn_MFShutdown || !fn_MFCreateAttributes || !fn_MFCreateMediaType ||
            !fn_MFCreateSourceReaderFromURL) {
            return;
        }

        // MF_VERSION = (0x0002 << 16) | 0x0070
        HRESULT hr = fn_MFStartup(0x00020070u, 0u);
        if (FAILED(hr)) {
            hr = fn_MFStartup(0x00010070u, 0u);
        }
        available = SUCCEEDED(hr);
    }

    ~MfRuntime() {
        if (available && fn_MFShutdown) {
            fn_MFShutdown();
        }
    }
};

MfRuntime& mfRuntime() {
    static MfRuntime rt;
    return rt;
}

std::wstring utf8ToWide(const char* utf8) {
    if (!utf8 || !utf8[0]) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out.data(), n);
    return out;
}

// ============================================================================
// Custom IMFByteStream + IMFAttributes over an owned memory buffer (VFS MP4)
// ============================================================================

class AsyncReadToken final : public IUnknown {
public:
    explicit AsyncReadToken(ULONG bytes_read) : bytes_read_(bytes_read) {}
    ULONG bytesRead() const noexcept { return bytes_read_; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (guidEq(riid, kGuidIidIUnknown)) {
            *ppv = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(ref_.fetch_add(1u, std::memory_order_relaxed) + 1u);
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = static_cast<ULONG>(ref_.fetch_sub(1u, std::memory_order_acq_rel) - 1u);
        if (r == 0u) delete this;
        return r;
    }

private:
    std::atomic<ULONG> ref_{1u};
    ULONG bytes_read_ = 0u;
};

class MemoryByteStream final : public IMFByteStream, public IMFAttributes {
public:
    MemoryByteStream(const void* data, size_t size, const char* mime_hint) {
        if (data && size > 0u) {
            const auto* bytes = static_cast<const uint8_t*>(data);
            buffer_.assign(bytes, bytes + size);
        }
        auto& rt = mfRuntime();
        if (rt.fn_MFCreateAttributes && SUCCEEDED(rt.fn_MFCreateAttributes(&attrs_, 2u)) && attrs_) {
            const std::wstring mime_w = (mime_hint && mime_hint[0])
                                            ? utf8ToWide(mime_hint)
                                            : std::wstring(L"video/mp4");
            if (!mime_w.empty()) {
                (void)attrs_->SetString(kGuidBytestreamContentType, mime_w.c_str());
            }
        }
    }

    ~MemoryByteStream() {
        if (attrs_) {
            attrs_->Release();
            attrs_ = nullptr;
        }
    }

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (guidEq(riid, kGuidIidIUnknown) || guidEq(riid, kGuidIidIMFByteStream)) {
            *ppv = static_cast<IMFByteStream*>(this);
            AddRef();
            return S_OK;
        }
        if (guidEq(riid, kGuidIidIMFAttributes) && attrs_) {
            *ppv = static_cast<IMFAttributes*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(ref_.fetch_add(1u, std::memory_order_relaxed) + 1u);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = static_cast<ULONG>(ref_.fetch_sub(1u, std::memory_order_acq_rel) - 1u);
        if (r == 0u) delete this;
        return r;
    }

    // IMFByteStream
    HRESULT STDMETHODCALLTYPE GetCapabilities(DWORD* pdwCapabilities) override {
        if (!pdwCapabilities) return E_POINTER;
        *pdwCapabilities = MFBYTESTREAM_IS_READABLE | MFBYTESTREAM_IS_SEEKABLE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetLength(QWORD* pqwLength) override {
        if (!pqwLength) return E_POINTER;
        *pqwLength = static_cast<QWORD>(buffer_.size());
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetLength(QWORD /*qwLength*/) override {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetCurrentPosition(QWORD* pqwPosition) override {
        if (!pqwPosition) return E_POINTER;
        std::lock_guard<std::mutex> lock(mutex_);
        *pqwPosition = static_cast<QWORD>(pos_);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetCurrentPosition(QWORD qwPosition) override {
        std::lock_guard<std::mutex> lock(mutex_);
        pos_ = std::min<size_t>(static_cast<size_t>(qwPosition), buffer_.size());
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE IsEndOfStream(WINBOOL* pfEndOfStream) override {
        if (!pfEndOfStream) return E_POINTER;
        std::lock_guard<std::mutex> lock(mutex_);
        *pfEndOfStream = (pos_ >= buffer_.size()) ? TRUE : FALSE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Read(BYTE* pb, ULONG cb, ULONG* pcbRead) override {
        if (!pb || !pcbRead) return E_POINTER;
        std::lock_guard<std::mutex> lock(mutex_);
        const size_t rem = (pos_ < buffer_.size()) ? (buffer_.size() - pos_) : 0u;
        const size_t n = std::min<size_t>(cb, rem);
        if (n > 0u) {
            std::memcpy(pb, buffer_.data() + pos_, n);
            pos_ += n;
        }
        *pcbRead = static_cast<ULONG>(n);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE BeginRead(BYTE* pb,
                                        ULONG cb,
                                        IMFAsyncCallback* pCallback,
                                        IUnknown* punkState) override {
        if (!pb || !pCallback) return E_POINTER;
        auto& rt = mfRuntime();
        if (!rt.fn_MFCreateAsyncResult || !rt.fn_MFInvokeCallback) {
            return E_NOTIMPL;
        }
        ULONG nread = 0u;
        const HRESULT hr_read = Read(pb, cb, &nread);
        auto* tok = new AsyncReadToken(nread);
        IMFAsyncResult* res = nullptr;
        const HRESULT hr = rt.fn_MFCreateAsyncResult(tok, pCallback, punkState, &res);
        tok->Release();
        if (FAILED(hr) || !res) {
            return FAILED(hr) ? hr : E_OUTOFMEMORY;
        }
        res->SetStatus(hr_read);
        (void)rt.fn_MFInvokeCallback(res);
        res->Release();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE EndRead(IMFAsyncResult* pResult, ULONG* pcbRead) override {
        if (!pResult || !pcbRead) return E_POINTER;
        *pcbRead = 0u;
        IUnknown* obj = nullptr;
        if (SUCCEEDED(pResult->GetObject(&obj)) && obj) {
            *pcbRead = static_cast<AsyncReadToken*>(obj)->bytesRead();
            obj->Release();
        }
        return pResult->GetStatus();
    }

    HRESULT STDMETHODCALLTYPE Write(const BYTE* /*pb*/, ULONG /*cb*/, ULONG* /*pcbWritten*/) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE BeginWrite(const BYTE* /*pb*/, ULONG /*cb*/,
                                         IMFAsyncCallback* /*pCallback*/, IUnknown* /*punkState*/) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE EndWrite(IMFAsyncResult* /*pResult*/, ULONG* /*pcbWritten*/) override {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE Seek(MFBYTESTREAM_SEEK_ORIGIN SeekOrigin,
                                   LONGLONG llSeekOffset,
                                   DWORD /*dwSeekFlags*/,
                                   QWORD* pqwCurrentPosition) override {
        std::lock_guard<std::mutex> lock(mutex_);
        int64_t next = 0;
        if (SeekOrigin == msoBegin) {
            next = llSeekOffset;
        } else if (SeekOrigin == msoCurrent) {
            next = static_cast<int64_t>(pos_) + llSeekOffset;
        } else {
            return E_INVALIDARG;
        }
        if (next < 0) next = 0;
        if (static_cast<uint64_t>(next) > buffer_.size()) {
            pos_ = buffer_.size();
        } else {
            pos_ = static_cast<size_t>(next);
        }
        if (pqwCurrentPosition) *pqwCurrentPosition = static_cast<QWORD>(pos_);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Flush() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Close() override { return S_OK; }

    // IMFAttributes delegation (COM identity preserved)
    HRESULT STDMETHODCALLTYPE GetItem(REFGUID k, PROPVARIANT* v) override { return attrs_ ? attrs_->GetItem(k, v) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE* t) override { return attrs_ ? attrs_->GetItemType(k, t) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE CompareItem(REFGUID k, REFPROPVARIANT v, WINBOOL* r) override { return attrs_ ? attrs_->CompareItem(k, v, r) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE Compare(IMFAttributes* o, MF_ATTRIBUTES_MATCH_TYPE m, WINBOOL* r) override { return attrs_ ? attrs_->Compare(o, m, r) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE GetUINT32(REFGUID k, UINT32* v) override { return attrs_ ? attrs_->GetUINT32(k, v) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE GetUINT64(REFGUID k, UINT64* v) override { return attrs_ ? attrs_->GetUINT64(k, v) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE GetDouble(REFGUID k, double* v) override { return attrs_ ? attrs_->GetDouble(k, v) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE GetGUID(REFGUID k, GUID* v) override { return attrs_ ? attrs_->GetGUID(k, v) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE GetStringLength(REFGUID k, UINT32* l) override { return attrs_ ? attrs_->GetStringLength(k, l) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE GetString(REFGUID k, LPWSTR s, UINT32 c, UINT32* l) override { return attrs_ ? attrs_->GetString(k, s, c, l) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE GetAllocatedString(REFGUID k, LPWSTR* s, UINT32* l) override { return attrs_ ? attrs_->GetAllocatedString(k, s, l) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE GetBlobSize(REFGUID k, UINT32* s) override { return attrs_ ? attrs_->GetBlobSize(k, s) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE GetBlob(REFGUID k, UINT8* b, UINT32 c, UINT32* s) override { return attrs_ ? attrs_->GetBlob(k, b, c, s) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE GetAllocatedBlob(REFGUID k, UINT8** b, UINT32* s) override { return attrs_ ? attrs_->GetAllocatedBlob(k, b, s) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE GetUnknown(REFGUID k, REFIID r, LPVOID* p) override { return attrs_ ? attrs_->GetUnknown(k, r, p) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE SetItem(REFGUID k, REFPROPVARIANT v) override { return attrs_ ? attrs_->SetItem(k, v) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE DeleteItem(REFGUID k) override { return attrs_ ? attrs_->DeleteItem(k) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE DeleteAllItems() override { return attrs_ ? attrs_->DeleteAllItems() : E_FAIL; }
    HRESULT STDMETHODCALLTYPE SetUINT32(REFGUID k, UINT32 v) override { return attrs_ ? attrs_->SetUINT32(k, v) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE SetUINT64(REFGUID k, UINT64 v) override { return attrs_ ? attrs_->SetUINT64(k, v) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE SetDouble(REFGUID k, double v) override { return attrs_ ? attrs_->SetDouble(k, v) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE SetGUID(REFGUID k, REFGUID v) override { return attrs_ ? attrs_->SetGUID(k, v) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE SetString(REFGUID k, LPCWSTR v) override { return attrs_ ? attrs_->SetString(k, v) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE SetBlob(REFGUID k, const UINT8* b, UINT32 c) override { return attrs_ ? attrs_->SetBlob(k, b, c) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE SetUnknown(REFGUID k, IUnknown* u) override { return attrs_ ? attrs_->SetUnknown(k, u) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE LockStore() override { return attrs_ ? attrs_->LockStore() : E_FAIL; }
    HRESULT STDMETHODCALLTYPE UnlockStore() override { return attrs_ ? attrs_->UnlockStore() : E_FAIL; }
    HRESULT STDMETHODCALLTYPE GetCount(UINT32* c) override { return attrs_ ? attrs_->GetCount(c) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE GetItemByIndex(UINT32 i, GUID* k, PROPVARIANT* v) override { return attrs_ ? attrs_->GetItemByIndex(i, k, v) : E_FAIL; }
    HRESULT STDMETHODCALLTYPE CopyAllItems(IMFAttributes* d) override { return attrs_ ? attrs_->CopyAllItems(d) : E_FAIL; }

private:
    std::atomic<ULONG> ref_{1u};
    std::mutex mutex_;
    std::vector<uint8_t> buffer_;
    size_t pos_ = 0u;
    IMFAttributes* attrs_ = nullptr;
};

struct DecodedFrameSlot {
    uint32_t width = 0;
    uint32_t height = 0;
    DongVideoPlaneFormat format = DONG_VIDEO_FORMAT_UNKNOWN;
    DongVideoColorSpace color_space = DONG_VIDEO_COLOR_SPACE_BT709;
    DongVideoColorRange color_range = DONG_VIDEO_COLOR_RANGE_LIMITED;
    uint64_t pts_us = 0;
    uint64_t duration_us = 0;
    uint64_t epoch = 0;
    uint32_t plane_count = 0;
    uint32_t plane_stride[DONG_VIDEO_MAX_PLANES]{};
    uint32_t plane_w[DONG_VIDEO_MAX_PLANES]{};
    uint32_t plane_h[DONG_VIDEO_MAX_PLANES]{};
    std::vector<uint8_t> plane_buf[DONG_VIDEO_MAX_PLANES];
};

struct AudioPcmRing {
    std::vector<float> buf;
    uint32_t channels = 0;
    uint32_t sample_rate = 0;
    uint32_t capacity_frames = 0;
    uint32_t read_idx = 0;
    uint32_t write_idx = 0;
    uint32_t count = 0;
    uint64_t head_pts_us = 0;
    bool head_pts_valid = false;

    void init(uint32_t sr, uint32_t ch) {
        sample_rate = sr;
        channels = ch;
        capacity_frames = std::max<uint32_t>(48000u, sr * 2u);
        buf.assign(static_cast<size_t>(capacity_frames) * ch, 0.0f);
        read_idx = 0;
        write_idx = 0;
        count = 0;
        head_pts_us = 0;
        head_pts_valid = false;
    }

    void clear(uint64_t new_pts_us) noexcept {
        read_idx = 0;
        write_idx = 0;
        count = 0;
        head_pts_us = new_pts_us;
        head_pts_valid = false;
    }

    uint32_t queuedFrames() const noexcept { return count; }
    uint32_t freeFrames() const noexcept { return capacity_frames - count; }

    void push(const float* src, uint32_t frames, uint64_t pts_us) noexcept {
        if (!src || frames == 0u || capacity_frames == 0u || channels == 0u) return;
        const uint32_t n = std::min(frames, freeFrames());
        if (n == 0u) return;
        if (!head_pts_valid) {
            head_pts_us = pts_us;
            head_pts_valid = true;
        }
        const uint32_t first = std::min(n, capacity_frames - write_idx);
        const uint32_t second = n - first;
        std::memcpy(buf.data() + static_cast<size_t>(write_idx) * channels,
                    src,
                    static_cast<size_t>(first) * channels * sizeof(float));
        if (second > 0u) {
            std::memcpy(buf.data(),
                        src + static_cast<size_t>(first) * channels,
                        static_cast<size_t>(second) * channels * sizeof(float));
        }
        write_idx = (write_idx + n) % capacity_frames;
        count += n;
    }

    uint32_t pop(float* dst, uint32_t max_frames, uint64_t* out_pts_us) noexcept {
        if (out_pts_us) *out_pts_us = head_pts_us;
        if (!dst || max_frames == 0u || count == 0u || channels == 0u) return 0u;
        const uint32_t n = std::min(max_frames, count);
        const uint32_t first = std::min(n, capacity_frames - read_idx);
        const uint32_t second = n - first;
        std::memcpy(dst,
                    buf.data() + static_cast<size_t>(read_idx) * channels,
                    static_cast<size_t>(first) * channels * sizeof(float));
        if (second > 0u) {
            std::memcpy(dst + static_cast<size_t>(first) * channels,
                        buf.data(),
                        static_cast<size_t>(second) * channels * sizeof(float));
        }
        read_idx = (read_idx + n) % capacity_frames;
        count -= n;
        if (sample_rate > 0u) {
            head_pts_us += (static_cast<uint64_t>(n) * 1000000ULL) / sample_rate;
        }
        return n;
    }
};

struct MfDecoder {
    std::wstring url_wide;
    MemoryByteStream* mem_stream = nullptr; // AddRef'd for open_memory
    std::mutex mutex;
    std::condition_variable cv_worker;
    std::condition_variable cv_init;

    bool init_done = false;
    bool init_ok = false;
    bool stop = false;
    bool paused = false;
    bool looping = false;
    bool eof_reached = false;
    bool audio_eof = false;
    bool has_pending_seek = false;
    uint64_t pending_seek_us = 0;

    DongVideoStreamInfo info{};
    DongVideoAudioInfo audio_info{};
    DongVideoStats stats{};

    static constexpr size_t kMaxQueuedFrames = 12u;
    std::deque<std::unique_ptr<DecodedFrameSlot>> queue;
    std::vector<std::unique_ptr<DecodedFrameSlot>> free_slots;
    std::vector<std::unique_ptr<DecodedFrameSlot>> checked_out;
    AudioPcmRing audio_ring;
    std::vector<float> audio_s16_scratch;

    uint64_t last_delivered_pts_us = 0;
    uint64_t worker_epoch = 0;
    uint64_t consumer_epoch = 0;
    bool delivered_any = false;
    std::atomic<uint64_t> target_pts_hint_us{0};

    std::thread worker;

    ~MfDecoder() {
        if (mem_stream) {
            mem_stream->Release();
            mem_stream = nullptr;
        }
    }

    std::unique_ptr<DecodedFrameSlot> borrowSlotLocked() {
        if (!free_slots.empty()) {
            auto s = std::move(free_slots.back());
            free_slots.pop_back();
            return s;
        }
        return std::make_unique<DecodedFrameSlot>();
    }

    void workerMain() {
        auto& rt = mfRuntime();
        const HRESULT hr_co = rt.fn_CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool co_inited = SUCCEEDED(hr_co);

        IMFSourceReader* reader = nullptr;
        IMFAttributes* attrs = nullptr;
        IMFMediaType* req_type = nullptr;
        IMFMediaType* cur_type = nullptr;
        DongVideoPlaneFormat active_fmt = DONG_VIDEO_FORMAT_NV12;
        uint32_t coded_width = 0;
        uint32_t coded_height = 0;
        uint32_t crop_x = 0;
        uint32_t crop_y = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        int32_t default_stride = 0;
        uint32_t fps_num = 30;
        uint32_t fps_den = 1;
        uint64_t duration_us = 0;
        DongVideoColorSpace color_space = DONG_VIDEO_COLOR_SPACE_BT709;
        DongVideoColorRange color_range = DONG_VIDEO_COLOR_RANGE_LIMITED;

        bool has_audio = false;
        bool audio_is_float = true;
        uint32_t audio_sr = 0;
        uint32_t audio_ch = 0;
        uint32_t audio_bits = 32;
        bool hw_transforms_enabled = false;
        const bool dxgi_mgr_available = (rt.fn_MFCreateDXGIDeviceManager != nullptr);

        auto cleanupCom = [&]() {
            if (cur_type) { cur_type->Release(); cur_type = nullptr; }
            if (req_type) { req_type->Release(); req_type = nullptr; }
            if (attrs) { attrs->Release(); attrs = nullptr; }
            if (reader) { reader->Release(); reader = nullptr; }
            if (co_inited) { rt.fn_CoUninitialize(); }
        };

        auto failInit = [&]() {
            {
                std::lock_guard<std::mutex> lock(mutex);
                init_ok = false;
                init_done = true;
            }
            cv_init.notify_all();
            cleanupCom();
        };

        auto openReaderWithAttrs = [&](bool enable_hw) -> HRESULT {
            if (attrs) { attrs->Release(); attrs = nullptr; }
            HRESULT hr = rt.fn_MFCreateAttributes(&attrs, enable_hw ? 2u : 1u);
            if (FAILED(hr) || !attrs) return FAILED(hr) ? hr : E_FAIL;
            attrs->SetUINT32(kGuidEnableVideoProc, TRUE);
            if (enable_hw) {
                attrs->SetUINT32(kGuidEnableHardwareTransforms, TRUE);
            }
            if (mem_stream && rt.fn_MFCreateSourceReaderFromByteStream) {
                hr = rt.fn_MFCreateSourceReaderFromByteStream(mem_stream, attrs, &reader);
            } else {
                hr = rt.fn_MFCreateSourceReaderFromURL(url_wide.c_str(), attrs, &reader);
            }
            attrs->Release();
            attrs = nullptr;
            return hr;
        };

        HRESULT hr_open = openReaderWithAttrs(true);
        if (SUCCEEDED(hr_open) && reader) {
            hw_transforms_enabled = true;
        } else {
            if (reader) { reader->Release(); reader = nullptr; }
            hr_open = openReaderWithAttrs(false);
        }
        if (FAILED(hr_open) || !reader) {
            failInit();
            return;
        }

        // Select first video stream; try enabling first audio stream too.
        reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
        reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);

        auto tryConfigureVideoFormat = [&](const GUID& subtype, DongVideoPlaneFormat fmt) -> bool {
            if (req_type) { req_type->Release(); req_type = nullptr; }
            if (FAILED(rt.fn_MFCreateMediaType(&req_type)) || !req_type) return false;
            req_type->SetGUID(kGuidMajorType, kGuidMediaTypeVideo);
            req_type->SetGUID(kGuidSubtype, subtype);
            HRESULT hr = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, req_type);
            req_type->Release();
            req_type = nullptr;
            if (SUCCEEDED(hr)) {
                active_fmt = fmt;
                return true;
            }
            return false;
        };

        if (!tryConfigureVideoFormat(kGuidVideoFormatNV12, DONG_VIDEO_FORMAT_NV12) &&
            !tryConfigureVideoFormat(kGuidVideoFormatRGB32, DONG_VIDEO_FORMAT_BGRA8)) {
            failInit();
            return;
        }

        auto tryConfigureAudioFormat = [&](const GUID& subtype, bool is_float) -> bool {
            IMFMediaType* areq = nullptr;
            if (FAILED(rt.fn_MFCreateMediaType(&areq)) || !areq) return false;
            areq->SetGUID(kGuidMajorType, kGuidMediaTypeAudio);
            areq->SetGUID(kGuidSubtype, subtype);
            const HRESULT hr = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, areq);
            areq->Release();
            if (FAILED(hr)) return false;

            IMFMediaType* acur = nullptr;
            if (FAILED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &acur)) || !acur) {
                return false;
            }
            UINT32 sr = 0, ch = 0, bits = is_float ? 32u : 16u;
            (void)acur->GetUINT32(kGuidAudioSamplesPerSec, &sr);
            (void)acur->GetUINT32(kGuidAudioNumChannels, &ch);
            (void)acur->GetUINT32(kGuidAudioBitsPerSample, &bits);
            acur->Release();
            if (sr == 0u || ch == 0u) return false;
            if ((is_float && bits != 32u) || (!is_float && bits != 16u)) return false;
            audio_is_float = is_float;
            audio_sr = sr;
            audio_ch = ch;
            audio_bits = bits;
            return true;
        };

        if (SUCCEEDED(reader->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE))) {
            if (tryConfigureAudioFormat(kGuidAudioFormatFloat, true) ||
                tryConfigureAudioFormat(kGuidAudioFormatPcm, false)) {
                has_audio = true;
            } else {
                (void)reader->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, FALSE);
            }
        }

        auto refreshMediaType = [&]() -> bool {
            if (cur_type) { cur_type->Release(); cur_type = nullptr; }
            if (FAILED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur_type)) || !cur_type) {
                return false;
            }
            UINT64 sz = 0;
            if (SUCCEEDED(cur_type->GetUINT64(kGuidFrameSize, &sz))) {
                coded_width = static_cast<uint32_t>(sz >> 32u);
                coded_height = static_cast<uint32_t>(sz & 0xFFFFFFFFu);
            }
            crop_x = 0u;
            crop_y = 0u;
            width = coded_width;
            height = coded_height;

            auto tryApplyAperture = [&](IMFMediaType* mt) -> bool {
                if (!mt || coded_width == 0u || coded_height == 0u) return false;
                MFVideoArea area{};
                UINT32 blob_sz = 0;
                HRESULT hr_ap = mt->GetBlob(
                    kGuidMinDisplayAperture, reinterpret_cast<UINT8*>(&area), sizeof(area), &blob_sz);
                if (FAILED(hr_ap) || blob_sz != sizeof(MFVideoArea)) {
                    blob_sz = 0;
                    hr_ap = mt->GetBlob(
                        kGuidGeometricAperture, reinterpret_cast<UINT8*>(&area), sizeof(area), &blob_sz);
                }
                if (SUCCEEDED(hr_ap) && blob_sz == sizeof(MFVideoArea) &&
                    area.Area.cx > 0 && area.Area.cy > 0) {
                    uint32_t cx = (area.OffsetX.value > 0) ? static_cast<uint32_t>(area.OffsetX.value) : 0u;
                    uint32_t cy = (area.OffsetY.value > 0) ? static_cast<uint32_t>(area.OffsetY.value) : 0u;
                    if (active_fmt == DONG_VIDEO_FORMAT_NV12) {
                        cx &= ~1u;
                        cy &= ~1u;
                    }
                    if (cx < coded_width && cy < coded_height) {
                        const uint32_t vw = std::min(static_cast<uint32_t>(area.Area.cx), coded_width - cx);
                        const uint32_t vh = std::min(static_cast<uint32_t>(area.Area.cy), coded_height - cy);
                        if (vw > 0u && vh > 0u) {
                            crop_x = cx;
                            crop_y = cy;
                            width = vw;
                            height = vh;
                            return true;
                        }
                    }
                }
                return false;
            };

            if (!tryApplyAperture(cur_type)) {
                IMFMediaType* native_type = nullptr;
                if (SUCCEEDED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0u, &native_type)) &&
                    native_type) {
                    if (!tryApplyAperture(native_type)) {
                        UINT64 nsz = 0;
                        if (SUCCEEDED(native_type->GetUINT64(kGuidFrameSize, &nsz))) {
                            const uint32_t nw = static_cast<uint32_t>(nsz >> 32u);
                            const uint32_t nh = static_cast<uint32_t>(nsz & 0xFFFFFFFFu);
                            if (nw > 0u && nh > 0u && nw <= coded_width && nh <= coded_height) {
                                width = nw;
                                height = nh;
                            }
                        }
                    }
                    native_type->Release();
                }
            }

            UINT64 fr = 0;
            if (SUCCEEDED(cur_type->GetUINT64(kGuidFrameRate, &fr))) {
                const uint32_t num = static_cast<uint32_t>(fr >> 32u);
                const uint32_t den = static_cast<uint32_t>(fr & 0xFFFFFFFFu);
                if (num > 0u && den > 0u) {
                    fps_num = num;
                    fps_den = den;
                }
            }
            UINT32 stride_u32 = 0;
            if (SUCCEEDED(cur_type->GetUINT32(kGuidDefaultStride, &stride_u32))) {
                default_stride = static_cast<int32_t>(stride_u32);
            } else {
                default_stride = (active_fmt == DONG_VIDEO_FORMAT_NV12)
                                     ? static_cast<int32_t>(coded_width)
                                     : static_cast<int32_t>(coded_width * 4u);
            }
            UINT32 yuv_mtx = 0;
            if (SUCCEEDED(cur_type->GetUINT32(kGuidYuvMatrix, &yuv_mtx))) {
                if (yuv_mtx == 2u) color_space = DONG_VIDEO_COLOR_SPACE_BT601;
                else if (yuv_mtx == 1u) color_space = DONG_VIDEO_COLOR_SPACE_BT709;
            } else {
                color_space = (height >= 720u) ? DONG_VIDEO_COLOR_SPACE_BT709 : DONG_VIDEO_COLOR_SPACE_BT601;
            }
            UINT32 nom_range = 0;
            if (SUCCEEDED(cur_type->GetUINT32(kGuidNominalRange, &nom_range))) {
                color_range = (nom_range == 1u) ? DONG_VIDEO_COLOR_RANGE_FULL
                                                : DONG_VIDEO_COLOR_RANGE_LIMITED;
            } else {
                color_range = (active_fmt == DONG_VIDEO_FORMAT_BGRA8)
                                  ? DONG_VIDEO_COLOR_RANGE_FULL
                                  : DONG_VIDEO_COLOR_RANGE_LIMITED;
            }
            return width > 0u && height > 0u;
        };

        if (!refreshMediaType()) {
            failInit();
            return;
        }

        PROPVARIANT dur_var;
        PropVariantInit(&dur_var);
        if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, kGuidPdDuration, &dur_var))) {
            if (dur_var.vt == VT_UI8) {
                duration_us = static_cast<uint64_t>(dur_var.uhVal.QuadPart) / 10ULL;
            } else if (dur_var.vt == VT_I8 && dur_var.hVal.QuadPart > 0) {
                duration_us = static_cast<uint64_t>(dur_var.hVal.QuadPart) / 10ULL;
            }
        }
        if (rt.fn_PropVariantClear) rt.fn_PropVariantClear(&dur_var);

        const uint32_t audio_low_water = has_audio ? std::max<uint32_t>(8000u, audio_sr / 4u) : 0u;
        const uint32_t audio_high_water = has_audio ? std::max<uint32_t>(24000u, (audio_sr * 3u) / 4u) : 0u;

        {
            std::lock_guard<std::mutex> lock(mutex);
            info.width = width;
            info.height = height;
            info.fps_num = fps_num;
            info.fps_den = fps_den;
            info.duration_us = duration_us;
            info.format = active_fmt;
            info.color_space = color_space;
            info.color_range = color_range;
            info.flags = has_audio ? DONG_VIDEO_STREAM_FLAG_HAS_AUDIO : DONG_VIDEO_STREAM_FLAG_NONE;
            audio_info.has_audio = has_audio ? 1u : 0u;
            audio_info.audio_sample_rate = audio_sr;
            audio_info.audio_channels = audio_ch;
            audio_info.flags = 0u;
            if (has_audio) {
                audio_ring.init(audio_sr, audio_ch);
            }
            stats.is_hardware_accelerated =
                (hw_transforms_enabled && dxgi_mgr_available && active_fmt == DONG_VIDEO_FORMAT_NV12)
                    ? 1u
                    : 0u;
            init_ok = true;
            init_done = true;
        }
        cv_init.notify_all();

        uint64_t cur_epoch = 0;
        while (true) {
            bool do_seek = false;
            uint64_t seek_us = 0;
            bool do_loop = false;
            bool read_audio = false;

            {
                std::unique_lock<std::mutex> lock(mutex);
                cv_worker.wait(lock, [&]() {
                    const bool need_video = (!eof_reached && queue.size() < kMaxQueuedFrames);
                    const bool need_audio = (has_audio && !audio_eof && audio_ring.queuedFrames() < audio_high_water);
                    return stop || has_pending_seek || need_video || need_audio;
                });
                if (stop) break;
                if (has_pending_seek) {
                    do_seek = true;
                    seek_us = pending_seek_us;
                    has_pending_seek = false;
                    eof_reached = false;
                    audio_eof = false;
                    while (!queue.empty()) {
                        free_slots.push_back(std::move(queue.front()));
                        queue.pop_front();
                    }
                    if (has_audio) {
                        audio_ring.clear(seek_us);
                    }
                    cur_epoch = ++worker_epoch;
                } else {
                    const bool need_video = (!eof_reached && queue.size() < kMaxQueuedFrames);
                    const bool audio_urgent = (has_audio && !audio_eof && audio_ring.queuedFrames() < audio_low_water);
                    const bool need_audio = (has_audio && !audio_eof && audio_ring.queuedFrames() < audio_high_water);
                    if (audio_urgent) {
                        read_audio = true;
                    } else if (need_video) {
                        read_audio = false;
                    } else if (need_audio) {
                        read_audio = true;
                    }
                }
                do_loop = looping;
            }

            if (do_seek) {
                PROPVARIANT pos;
                PropVariantInit(&pos);
                pos.vt = VT_I8;
                pos.hVal.QuadPart = static_cast<LONGLONG>(seek_us * 10ULL);
                (void)reader->SetCurrentPosition(kGuidNull, pos);
                if (rt.fn_PropVariantClear) rt.fn_PropVariantClear(&pos);
                continue;
            }

            const DWORD req_stream = read_audio
                                         ? static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM)
                                         : static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
            DWORD stream_idx = 0;
            DWORD flags = 0;
            LONGLONG ts_100ns = 0;
            IMFSample* sample = nullptr;
            const HRESULT hr = reader->ReadSample(req_stream, 0u, &stream_idx, &flags, &ts_100ns, &sample);

            if (FAILED(hr)) {
                if (sample) sample->Release();
                std::lock_guard<std::mutex> lock(mutex);
                if (read_audio) audio_eof = true;
                else eof_reached = true;
                continue;
            }

            if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                if (read_audio) {
                    IMFMediaType* acur = nullptr;
                    if (SUCCEEDED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &acur)) && acur) {
                        UINT32 sr = 0, ch = 0, bits = audio_bits;
                        (void)acur->GetUINT32(kGuidAudioSamplesPerSec, &sr);
                        (void)acur->GetUINT32(kGuidAudioNumChannels, &ch);
                        (void)acur->GetUINT32(kGuidAudioBitsPerSample, &bits);
                        acur->Release();
                        if (sr > 0u && ch > 0u && (sr != audio_sr || ch != audio_ch)) {
                            audio_sr = sr;
                            audio_ch = ch;
                            audio_bits = bits;
                            std::lock_guard<std::mutex> lock(mutex);
                            audio_info.audio_sample_rate = sr;
                            audio_info.audio_channels = ch;
                            audio_ring.init(sr, ch);
                        }
                    }
                } else if (refreshMediaType()) {
                    std::lock_guard<std::mutex> lock(mutex);
                    info.width = width;
                    info.height = height;
                    info.fps_num = fps_num;
                    info.fps_den = fps_den;
                    info.color_space = color_space;
                    info.color_range = color_range;
                }
            }

            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                if (sample) sample->Release();
                bool loop_now = false;
                bool both_eof = false;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (read_audio) {
                        audio_eof = true;
                    } else {
                        eof_reached = true;
                    }
                    loop_now = looping;
                    both_eof = eof_reached && (!has_audio || audio_eof);
                }
                if ((loop_now || do_loop) && !read_audio) {
                    // Restart reader from 0 when video hits EOS while looping (keeping audio aligned).
                    PROPVARIANT pos;
                    PropVariantInit(&pos);
                    pos.vt = VT_I8;
                    pos.hVal.QuadPart = 0;
                    if (SUCCEEDED(reader->SetCurrentPosition(kGuidNull, pos))) {
                        std::lock_guard<std::mutex> lock(mutex);
                        eof_reached = false;
                        audio_eof = false;
                        cur_epoch = ++worker_epoch;
                    }
                    if (rt.fn_PropVariantClear) rt.fn_PropVariantClear(&pos);
                } else if ((loop_now || do_loop) && both_eof) {
                    PROPVARIANT pos;
                    PropVariantInit(&pos);
                    pos.vt = VT_I8;
                    pos.hVal.QuadPart = 0;
                    if (SUCCEEDED(reader->SetCurrentPosition(kGuidNull, pos))) {
                        std::lock_guard<std::mutex> lock(mutex);
                        eof_reached = false;
                        audio_eof = false;
                        cur_epoch = ++worker_epoch;
                    }
                    if (rt.fn_PropVariantClear) rt.fn_PropVariantClear(&pos);
                }
                continue;
            }

            if (!sample) {
                continue;
            }

            if (read_audio) {
                IMFMediaBuffer* abuf = nullptr;
                if (SUCCEEDED(sample->ConvertToContiguousBuffer(&abuf)) && abuf) {
                    BYTE* ptr = nullptr;
                    DWORD max_len = 0, cur_len = 0;
                    if (SUCCEEDED(abuf->Lock(&ptr, &max_len, &cur_len)) && ptr && cur_len > 0u) {
                        const uint64_t pts_us = (ts_100ns > 0) ? static_cast<uint64_t>(ts_100ns) / 10ULL : 0ULL;
                        const size_t bytes_per_frame =
                            static_cast<size_t>(audio_ch) * (audio_is_float ? sizeof(float) : sizeof(int16_t));
                        const uint32_t frames = (bytes_per_frame > 0u)
                                                    ? static_cast<uint32_t>(cur_len / bytes_per_frame)
                                                    : 0u;
                        if (frames > 0u) {
                            std::lock_guard<std::mutex> lock(mutex);
                            if (!has_pending_seek) {
                                if (audio_is_float) {
                                    audio_ring.push(reinterpret_cast<const float*>(ptr), frames, pts_us);
                                } else {
                                    const auto* s16 = reinterpret_cast<const int16_t*>(ptr);
                                    const size_t samples = static_cast<size_t>(frames) * audio_ch;
                                    audio_s16_scratch.resize(samples);
                                    for (size_t i = 0; i < samples; ++i) {
                                        audio_s16_scratch[i] = static_cast<float>(s16[i]) * (1.0f / 32768.0f);
                                    }
                                    audio_ring.push(audio_s16_scratch.data(), frames, pts_us);
                                }
                            }
                        }
                        abuf->Unlock();
                    }
                    abuf->Release();
                }
                sample->Release();
                continue;
            }

            // Video sample decode path.
            const uint64_t sample_pts_us = (ts_100ns > 0) ? static_cast<uint64_t>(ts_100ns) / 10ULL : 0ULL;
            const uint64_t hint_pts_us = target_pts_hint_us.load(std::memory_order_relaxed);
            if (hint_pts_us > 0ULL && sample_pts_us + 70000ULL < hint_pts_us &&
                (duration_us == 0ULL || sample_pts_us + 150000ULL < duration_us)) {
                bool can_skip = false;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (delivered_any && !has_pending_seek && cur_epoch == consumer_epoch) {
                        can_skip = true;
                        stats.dropped_frames++;
                    }
                }
                if (can_skip) {
                    sample->Release();
                    continue;
                }
            }

            IMFMediaBuffer* buf = nullptr;
            if (FAILED(sample->ConvertToContiguousBuffer(&buf)) || !buf) {
                sample->Release();
                continue;
            }

            LONGLONG sample_dur_100ns = 0;
            (void)sample->GetSampleDuration(&sample_dur_100ns);

            BYTE* src_ptr = nullptr;
            BYTE* buf_start = nullptr;
            LONG src_pitch = 0;
            DWORD max_len = 0;
            DWORD cur_len = 0;
            IMF2DBuffer2* buf2d2 = nullptr;
            IMF2DBuffer* buf2d = nullptr;
            bool locked_2d2 = false;
            bool locked_2d = false;
            bool locked_1d = false;

            if (SUCCEEDED(buf->QueryInterface(kGuidIidIMF2DBuffer2, reinterpret_cast<void**>(&buf2d2))) && buf2d2) {
                if (SUCCEEDED(buf2d2->Lock2DSize(MF2DBuffer_LockFlags_Read, &src_ptr, &src_pitch, &buf_start, &cur_len)) &&
                    src_ptr) {
                    locked_2d2 = true;
                } else {
                    buf2d2->Release();
                    buf2d2 = nullptr;
                }
            }
            if (!locked_2d2) {
                if (SUCCEEDED(buf->QueryInterface(kGuidIidIMF2DBuffer, reinterpret_cast<void**>(&buf2d))) && buf2d) {
                    if (SUCCEEDED(buf2d->Lock2D(&src_ptr, &src_pitch)) && src_ptr) {
                        locked_2d = true;
                        (void)buf->GetCurrentLength(&cur_len);
                    } else {
                        buf2d->Release();
                        buf2d = nullptr;
                    }
                }
            }
            if (!locked_2d2 && !locked_2d) {
                if (SUCCEEDED(buf->Lock(&src_ptr, &max_len, &cur_len)) && src_ptr) {
                    locked_1d = true;
                    src_pitch = (default_stride != 0)
                                    ? default_stride
                                    : static_cast<LONG>(active_fmt == DONG_VIDEO_FORMAT_NV12 ? coded_width : coded_width * 4u);
                }
            }

            if ((locked_2d2 || locked_2d || locked_1d) && src_ptr && width > 0u && height > 0u) {
                std::unique_ptr<DecodedFrameSlot> slot;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    slot = borrowSlotLocked();
                }

                slot->width = width;
                slot->height = height;
                slot->format = active_fmt;
                slot->color_space = color_space;
                slot->color_range = color_range;
                slot->pts_us = sample_pts_us;
                slot->duration_us = (sample_dur_100ns > 0)
                                        ? static_cast<uint64_t>(sample_dur_100ns) / 10ULL
                                        : (fps_num > 0u ? (1000000ULL * fps_den / fps_num) : 33333ULL);

                if (active_fmt == DONG_VIDEO_FORMAT_NV12) {
                    const uint32_t y_stride = width;
                    const uint32_t uv_h = (height + 1u) / 2u;
                    const uint32_t uv_w = (width + 1u) / 2u;
                    const uint32_t uv_row_bytes = uv_w * 2u;

                    slot->plane_count = 2u;
                    slot->plane_w[0] = width;
                    slot->plane_h[0] = height;
                    slot->plane_stride[0] = y_stride;
                    slot->plane_buf[0].resize(static_cast<size_t>(y_stride) * height);

                    slot->plane_w[1] = uv_w;
                    slot->plane_h[1] = uv_h;
                    slot->plane_stride[1] = uv_row_bytes;
                    slot->plane_buf[1].resize(static_cast<size_t>(uv_row_bytes) * uv_h);

                    const int64_t abs_pitch = (src_pitch >= 0) ? static_cast<int64_t>(src_pitch)
                                                               : -static_cast<int64_t>(src_pitch);
                    const uint8_t* y_src = src_ptr +
                                           static_cast<size_t>(crop_y) * static_cast<size_t>(abs_pitch) +
                                           static_cast<size_t>(crop_x);
                    for (uint32_t row = 0; row < height; ++row) {
                        std::memcpy(slot->plane_buf[0].data() + static_cast<size_t>(row) * y_stride,
                                    y_src + static_cast<size_t>(row) * static_cast<size_t>(abs_pitch),
                                    y_stride);
                    }

                    size_t plane_rows = static_cast<size_t>(coded_height > 0u ? coded_height : height);
                    if (cur_len > 0u && abs_pitch > 0) {
                        const size_t total_rows = static_cast<size_t>(cur_len) / static_cast<size_t>(abs_pitch);
                        const size_t expected_coded_rows = plane_rows + ((plane_rows + 1u) / 2u);
                        if (total_rows > expected_coded_rows) {
                            const size_t aligned_h = (plane_rows + 15u) & ~size_t(15u);
                            if (total_rows == aligned_h + ((aligned_h + 1u) / 2u)) {
                                plane_rows = aligned_h;
                            }
                        }
                    }
                    const size_t uv_offset = plane_rows * static_cast<size_t>(abs_pitch) +
                                             static_cast<size_t>(crop_y / 2u) * static_cast<size_t>(abs_pitch) +
                                             static_cast<size_t>(crop_x & ~1u);
                    const uint8_t* uv_src = src_ptr + uv_offset;
                    for (uint32_t row = 0; row < uv_h; ++row) {
                        std::memcpy(slot->plane_buf[1].data() + static_cast<size_t>(row) * uv_row_bytes,
                                    uv_src + static_cast<size_t>(row) * static_cast<size_t>(abs_pitch),
                                    uv_row_bytes);
                    }
                } else {
                    const uint32_t dst_stride = width * 4u;
                    slot->plane_count = 1u;
                    slot->plane_w[0] = width;
                    slot->plane_h[0] = height;
                    slot->plane_stride[0] = dst_stride;
                    slot->plane_buf[0].resize(static_cast<size_t>(dst_stride) * height);

                    const bool bottom_up = (src_pitch < 0);
                    const int64_t abs_pitch = bottom_up ? -static_cast<int64_t>(src_pitch)
                                                        : static_cast<int64_t>(src_pitch);
                    for (uint32_t row = 0; row < height; ++row) {
                        const size_t src_row = static_cast<size_t>(crop_y + row);
                        const uint8_t* srow = (bottom_up
                                                   ? (src_ptr + static_cast<int64_t>(src_row) * src_pitch)
                                                   : (src_ptr + src_row * static_cast<size_t>(abs_pitch))) +
                                              static_cast<size_t>(crop_x) * 4u;
                        uint8_t* drow = slot->plane_buf[0].data() + static_cast<size_t>(row) * dst_stride;
                        for (uint32_t x = 0; x < width; ++x) {
                            drow[x * 4u + 0u] = srow[x * 4u + 0u];
                            drow[x * 4u + 1u] = srow[x * 4u + 1u];
                            drow[x * 4u + 2u] = srow[x * 4u + 2u];
                            drow[x * 4u + 3u] = 255u;
                        }
                    }
                }

                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (has_pending_seek) {
                        free_slots.push_back(std::move(slot));
                    } else {
                        slot->epoch = cur_epoch;
                        stats.decoded_frames++;
                        stats.last_pts_us = slot->pts_us;
                        queue.push_back(std::move(slot));
                    }
                }
            }

            if (locked_2d2 && buf2d2) {
                buf2d2->Unlock2D();
                buf2d2->Release();
            } else if (locked_2d && buf2d) {
                buf2d->Unlock2D();
                buf2d->Release();
            } else if (locked_1d) {
                buf->Unlock();
            }
            buf->Release();
            sample->Release();
        }

        cleanupCom();
    }
};

DongVideoResult startMfDecoder(std::unique_ptr<MfDecoder> dec, DongVideoDecoder** out_decoder) {
    dec->worker = std::thread(&MfDecoder::workerMain, dec.get());
    {
        std::unique_lock<std::mutex> lock(dec->mutex);
        dec->cv_init.wait(lock, [&]() { return dec->init_done; });
        if (!dec->init_ok) {
            dec->stop = true;
            lock.unlock();
            dec->cv_worker.notify_all();
            if (dec->worker.joinable()) dec->worker.join();
            return DONG_VIDEO_ERR_IO;
        }
    }
    *out_decoder = reinterpret_cast<DongVideoDecoder*>(dec.release());
    return DONG_VIDEO_OK;
}

DongVideoResult mfOpen(void* /*ctx*/, const char* uri, DongVideoDecoder** out_decoder) {
    if (!uri || !uri[0] || !out_decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    *out_decoder = nullptr;
    if (!mfRuntime().available) return DONG_VIDEO_ERR_UNSUPPORTED;

    auto dec = std::make_unique<MfDecoder>();
    dec->url_wide = utf8ToWide(uri);
    if (dec->url_wide.empty()) return DONG_VIDEO_ERR_INVALID_ARG;
    return startMfDecoder(std::move(dec), out_decoder);
}

DongVideoResult mfOpenMemory(void* /*ctx*/,
                             const void* data,
                             size_t size,
                             const char* mime_hint,
                             DongVideoDecoder** out_decoder) {
    if (!data || size == 0u || !out_decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    *out_decoder = nullptr;
    auto& rt = mfRuntime();
    if (!rt.available || !rt.fn_MFCreateSourceReaderFromByteStream) {
        return DONG_VIDEO_ERR_UNSUPPORTED;
    }

    auto dec = std::make_unique<MfDecoder>();
    dec->mem_stream = new MemoryByteStream(data, size, mime_hint);
    return startMfDecoder(std::move(dec), out_decoder);
}

void mfClose(DongVideoDecoder* decoder) {
    if (!decoder) return;
    auto* dec = reinterpret_cast<MfDecoder*>(decoder);
    {
        std::lock_guard<std::mutex> lock(dec->mutex);
        dec->stop = true;
    }
    dec->cv_worker.notify_all();
    if (dec->worker.joinable()) {
        dec->worker.join();
    }
    delete dec;
}

DongVideoResult mfGetInfo(const DongVideoDecoder* decoder, DongVideoStreamInfo* out_info) {
    if (!decoder || !out_info) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = const_cast<MfDecoder*>(reinterpret_cast<const MfDecoder*>(decoder));
    std::lock_guard<std::mutex> lock(dec->mutex);
    *out_info = dec->info;
    return DONG_VIDEO_OK;
}

DongVideoResult mfAcquireFrame(DongVideoDecoder* decoder,
                               uint64_t target_pts_us,
                               DongVideoFrameDesc* out_frame) {
    if (!decoder || !out_frame) return DONG_VIDEO_ERR_INVALID_ARG;
    std::memset(out_frame, 0, sizeof(*out_frame));

    auto* dec = reinterpret_cast<MfDecoder*>(decoder);
    dec->target_pts_hint_us.store(target_pts_us, std::memory_order_relaxed);
    std::unique_lock<std::mutex> lock(dec->mutex);

    if (dec->has_pending_seek) {
        lock.unlock();
        dec->cv_worker.notify_one();
        return DONG_VIDEO_WOULD_BLOCK;
    }

    if (dec->queue.empty()) {
        if (dec->eof_reached && !dec->looping) {
            return DONG_VIDEO_EOF;
        }
        lock.unlock();
        dec->cv_worker.notify_one();
        return DONG_VIDEO_WOULD_BLOCK;
    }

    std::unique_ptr<DecodedFrameSlot> chosen;
    if (!dec->delivered_any) {
        dec->consumer_epoch = dec->queue.front()->epoch;
        while (!dec->queue.empty() && dec->queue.front()->epoch == dec->consumer_epoch) {
            if (chosen && dec->queue.front()->pts_us > target_pts_us) {
                break;
            }
            if (chosen) {
                dec->stats.dropped_frames++;
                dec->free_slots.push_back(std::move(chosen));
            }
            chosen = std::move(dec->queue.front());
            dec->queue.pop_front();
        }
        dec->delivered_any = (chosen != nullptr);
    } else {
        const bool clock_wrapped =
            dec->looping && (target_pts_us + 250000ULL < dec->last_delivered_pts_us);

        if (clock_wrapped) {
            while (!dec->queue.empty() && dec->queue.front()->epoch <= dec->consumer_epoch) {
                dec->free_slots.push_back(std::move(dec->queue.front()));
                dec->queue.pop_front();
            }
            if (!dec->queue.empty()) {
                dec->consumer_epoch = dec->queue.front()->epoch;
                dec->last_delivered_pts_us = 0ULL;
            } else {
                dec->has_pending_seek = true;
                dec->pending_seek_us = (target_pts_us < 100000ULL) ? 0ULL : target_pts_us;
                dec->eof_reached = false;
                dec->audio_eof = false;
                dec->delivered_any = false;
                dec->last_delivered_pts_us = dec->pending_seek_us;
                lock.unlock();
                dec->cv_worker.notify_one();
                return DONG_VIDEO_WOULD_BLOCK;
            }
        }

        while (!dec->queue.empty() && dec->queue.front()->epoch < dec->consumer_epoch) {
            dec->free_slots.push_back(std::move(dec->queue.front()));
            dec->queue.pop_front();
        }
        if (dec->queue.empty()) {
            lock.unlock();
            dec->cv_worker.notify_one();
            return DONG_VIDEO_WOULD_BLOCK;
        }

        const uint64_t front_epoch = dec->queue.front()->epoch;
        const uint64_t front_pts = dec->queue.front()->pts_us;

        if (front_epoch > dec->consumer_epoch) {
            if (target_pts_us > front_pts + 250000ULL) {
                return DONG_VIDEO_WOULD_BLOCK;
            }
            dec->consumer_epoch = front_epoch;
            dec->last_delivered_pts_us = 0ULL;
        } else if (front_pts > target_pts_us + 500000ULL && dec->looping) {
            while (!dec->queue.empty()) {
                dec->free_slots.push_back(std::move(dec->queue.front()));
                dec->queue.pop_front();
            }
            dec->has_pending_seek = true;
            dec->pending_seek_us = (target_pts_us < 100000ULL) ? 0ULL : target_pts_us;
            dec->eof_reached = false;
            dec->audio_eof = false;
            dec->delivered_any = false;
            dec->last_delivered_pts_us = dec->pending_seek_us;
            lock.unlock();
            dec->cv_worker.notify_one();
            return DONG_VIDEO_WOULD_BLOCK;
        } else if (front_pts > target_pts_us + 4000ULL) {
            return DONG_VIDEO_WOULD_BLOCK;
        }

        while (!dec->queue.empty() && dec->queue.front()->epoch == dec->consumer_epoch) {
            const uint64_t cand_pts = dec->queue.front()->pts_us;
            if (chosen && cand_pts > target_pts_us) {
                break;
            }
            if (chosen) {
                dec->stats.dropped_frames++;
                dec->free_slots.push_back(std::move(chosen));
            }
            chosen = std::move(dec->queue.front());
            dec->queue.pop_front();
        }
    }

    if (!chosen) {
        return DONG_VIDEO_WOULD_BLOCK;
    }

    dec->last_delivered_pts_us = chosen->pts_us;
    out_frame->width = chosen->width;
    out_frame->height = chosen->height;
    out_frame->format = chosen->format;
    out_frame->color_space = chosen->color_space;
    out_frame->color_range = chosen->color_range;
    out_frame->flags = DONG_VIDEO_FRAME_FLAG_NONE;
    out_frame->plane_count = chosen->plane_count;
    out_frame->pts_us = chosen->pts_us;
    out_frame->duration_us = chosen->duration_us;
    for (uint32_t i = 0; i < chosen->plane_count && i < DONG_VIDEO_MAX_PLANES; ++i) {
        out_frame->planes[i].data = chosen->plane_buf[i].data();
        out_frame->planes[i].size = chosen->plane_buf[i].size();
        out_frame->planes[i].stride = chosen->plane_stride[i];
        out_frame->planes[i].width = chosen->plane_w[i];
        out_frame->planes[i].height = chosen->plane_h[i];
    }
    out_frame->frame_token = chosen.get();
    dec->checked_out.push_back(std::move(chosen));

    lock.unlock();
    dec->cv_worker.notify_one();
    return DONG_VIDEO_OK;
}

void mfReleaseFrame(DongVideoDecoder* decoder, const DongVideoFrameDesc* frame) {
    if (!decoder || !frame || !frame->frame_token) return;
    auto* dec = reinterpret_cast<MfDecoder*>(decoder);
    std::lock_guard<std::mutex> lock(dec->mutex);
    for (size_t i = 0; i < dec->checked_out.size(); ++i) {
        if (dec->checked_out[i].get() == frame->frame_token) {
            dec->free_slots.push_back(std::move(dec->checked_out[i]));
            dec->checked_out.erase(dec->checked_out.begin() + static_cast<ptrdiff_t>(i));
            return;
        }
    }
}

DongVideoResult mfSeek(DongVideoDecoder* decoder, uint64_t pts_us) {
    if (!decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = reinterpret_cast<MfDecoder*>(decoder);
    dec->target_pts_hint_us.store(pts_us, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(dec->mutex);
        while (!dec->queue.empty()) {
            dec->free_slots.push_back(std::move(dec->queue.front()));
            dec->queue.pop_front();
        }
        if (dec->audio_info.has_audio) {
            dec->audio_ring.clear(pts_us);
        }
        dec->has_pending_seek = true;
        dec->pending_seek_us = pts_us;
        dec->eof_reached = false;
        dec->audio_eof = false;
        dec->delivered_any = false;
        dec->last_delivered_pts_us = pts_us;
    }
    dec->cv_worker.notify_one();
    return DONG_VIDEO_OK;
}

DongVideoResult mfSetLooping(DongVideoDecoder* decoder, uint32_t loop) {
    if (!decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = reinterpret_cast<MfDecoder*>(decoder);
    {
        std::lock_guard<std::mutex> lock(dec->mutex);
        dec->looping = (loop != 0u);
    }
    dec->cv_worker.notify_one();
    return DONG_VIDEO_OK;
}

void mfSetPaused(DongVideoDecoder* decoder, uint32_t paused) {
    if (!decoder) return;
    auto* dec = reinterpret_cast<MfDecoder*>(decoder);
    std::lock_guard<std::mutex> lock(dec->mutex);
    dec->paused = (paused != 0u);
}

DongVideoResult mfGetStats(const DongVideoDecoder* decoder, DongVideoStats* out_stats) {
    if (!decoder || !out_stats) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = const_cast<MfDecoder*>(reinterpret_cast<const MfDecoder*>(decoder));
    std::lock_guard<std::mutex> lock(dec->mutex);
    *out_stats = dec->stats;
    return DONG_VIDEO_OK;
}

DongVideoResult mfGetAudioInfo(const DongVideoDecoder* decoder, DongVideoAudioInfo* out_audio) {
    if (!decoder || !out_audio) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = const_cast<MfDecoder*>(reinterpret_cast<const MfDecoder*>(decoder));
    std::lock_guard<std::mutex> lock(dec->mutex);
    *out_audio = dec->audio_info;
    return DONG_VIDEO_OK;
}

DongVideoResult mfAcquireAudioFrames(DongVideoDecoder* decoder,
                                     float* out_interleaved_pcm,
                                     uint32_t max_frames,
                                     uint32_t* out_frames_read,
                                     uint64_t* out_pts_us) {
    if (!decoder || (max_frames > 0u && !out_interleaved_pcm)) return DONG_VIDEO_ERR_INVALID_ARG;
    if (out_frames_read) *out_frames_read = 0u;
    if (out_pts_us) *out_pts_us = 0ULL;

    auto* dec = reinterpret_cast<MfDecoder*>(decoder);
    std::unique_lock<std::mutex> lock(dec->mutex);
    if (!dec->audio_info.has_audio) {
        return DONG_VIDEO_EOF;
    }
    if (dec->has_pending_seek) {
        lock.unlock();
        dec->cv_worker.notify_one();
        return DONG_VIDEO_WOULD_BLOCK;
    }
    if (dec->audio_ring.queuedFrames() == 0u) {
        if (dec->audio_eof && !dec->looping) {
            return DONG_VIDEO_EOF;
        }
        lock.unlock();
        dec->cv_worker.notify_one();
        return DONG_VIDEO_WOULD_BLOCK;
    }
    const uint32_t got = dec->audio_ring.pop(out_interleaved_pcm, max_frames, out_pts_us);
    if (out_frames_read) *out_frames_read = got;
    lock.unlock();
    dec->cv_worker.notify_one();
    return (got > 0u) ? DONG_VIDEO_OK : DONG_VIDEO_WOULD_BLOCK;
}

const DongVideoDecoderVTable kMfVTable = {
    DONG_VIDEO_PROVIDER_API_VERSION,
    static_cast<uint32_t>(sizeof(DongVideoDecoderVTable)),
    (1u << DONG_VIDEO_FORMAT_NV12) | (1u << DONG_VIDEO_FORMAT_BGRA8),
    DONG_VIDEO_CAP_HARDWARE | DONG_VIDEO_CAP_YUV_PLANES |
        DONG_VIDEO_CAP_SEEK | DONG_VIDEO_CAP_LOOP | DONG_VIDEO_CAP_AUDIO,
    "mediafoundation",
    &mfOpen,
    &mfOpenMemory,
    &mfClose,
    &mfGetInfo,
    &mfAcquireFrame,
    &mfReleaseFrame,
    &mfSeek,
    &mfSetLooping,
    &mfSetPaused,
    &mfGetStats,
    {nullptr, nullptr, nullptr, nullptr},
    &mfGetAudioInfo,
    &mfAcquireAudioFrames,
    {nullptr, nullptr},
};

} // namespace

DongVideoProvider defaultPlatformVideoProvider() noexcept {
    if (!mfRuntime().available) {
        return DongVideoProvider{nullptr, nullptr};
    }
    return DongVideoProvider{&kMfVTable, nullptr};
}

} // namespace dong::media

#elif defined(__wasm__) || (!defined(__APPLE__) && !defined(__ANDROID__) && !defined(__linux__))

namespace dong::media {

DongVideoProvider defaultPlatformVideoProvider() noexcept {
    return DongVideoProvider{nullptr, nullptr};
}

} // namespace dong::media

#endif
