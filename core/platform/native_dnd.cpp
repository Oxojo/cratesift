#include "core/platform/native_dnd.hpp"

#include "core/common/paths.hpp"

#include <filesystem>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objidl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <ole2.h>
#include <atomic>
#include <cstring>
#include <vector>

namespace cratesift::platform {

namespace {

std::wstring widen(const std::string& utf8) {
    if (utf8.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), len);
    return out;
}

class FileDataObject final : public IDataObject {
public:
    explicit FileDataObject(std::vector<std::string> paths) : paths_(std::move(paths)) {}
    ~FileDataObject() = default;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDataObject) {
            *ppv = static_cast<IDataObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* format, STGMEDIUM* medium) override {
        if (!format || !medium) return E_POINTER;
        if (format->cfFormat == CF_HDROP && (format->tymed & TYMED_HGLOBAL)) {
            medium->tymed = TYMED_HGLOBAL;
            medium->pUnkForRelease = nullptr;
            medium->hGlobal = buildDropHandle();
            return medium->hGlobal ? S_OK : E_OUTOFMEMORY;
        }
        return DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* format) override {
        if (!format) return E_POINTER;
        if (format->cfFormat == CF_HDROP && (format->tymed & TYMED_HGLOBAL)) return S_OK;
        return DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override {
        if (out) out->ptd = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC** enum_out) override {
        if (direction != DATADIR_GET) return E_NOTIMPL;
        if (!enum_out) return E_POINTER;
        FORMATETC fmt{};
        fmt.cfFormat = CF_HDROP;
        fmt.ptd = nullptr;
        fmt.dwAspect = DVASPECT_CONTENT;
        fmt.lindex = -1;
        fmt.tymed = TYMED_HGLOBAL;
        return SHCreateStdEnumFmtEtc(1, &fmt, enum_out);
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
    HGLOBAL buildDropHandle() {
        // DROPFILES header + UTF-16 double-NUL terminated file list.
        size_t total_chars = 0;
        std::vector<std::wstring> wide_paths;
        wide_paths.reserve(paths_.size());
        for (const auto& path : paths_) {
            wide_paths.push_back(widen(path));
            total_chars += wide_paths.back().size() + 1;
        }
        total_chars += 1; // final NUL
        const size_t bytes = sizeof(DROPFILES) + total_chars * sizeof(wchar_t);
        HGLOBAL global = GlobalAlloc(GHND | GMEM_MOVEABLE, bytes);
        if (!global) return nullptr;
        auto* base = static_cast<uint8_t*>(GlobalLock(global));
        if (!base) {
            GlobalFree(global);
            return nullptr;
        }
        std::memset(base, 0, bytes);
        auto* drop = reinterpret_cast<DROPFILES*>(base);
        drop->pFiles = sizeof(DROPFILES);
        drop->fWide = TRUE;
        wchar_t* cursor = reinterpret_cast<wchar_t*>(base + sizeof(DROPFILES));
        for (const auto& wp : wide_paths) {
            if (!wp.empty()) std::memcpy(cursor, wp.c_str(), (wp.size() + 1) * sizeof(wchar_t));
            cursor += wp.size() + 1;
        }
        *cursor = L'\0';
        GlobalUnlock(global);
        return global;
    }

    std::atomic<ULONG> refs_{1};
    std::vector<std::string> paths_;
};

class FileDropSource final : public IDropSource {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropSource) {
            *ppv = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape_pressed, DWORD key_state) override {
        if (escape_pressed) return DRAGDROP_S_CANCEL;
        if (!(key_state & MK_LBUTTON)) return DRAGDROP_S_DROP;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }

private:
    std::atomic<ULONG> refs_{1};
};

} // namespace

bool startFileDrag(void* native_window_handle, const std::vector<std::string>& utf8_paths, bool copy) {
    (void)native_window_handle;
    if (utf8_paths.empty()) return false;
    // Filter to existing files so DAWs receive valid items.
    std::vector<std::string> existing;
    for (const auto& p : utf8_paths) {
        std::error_code ec;
        if (std::filesystem::exists(pathFromUtf8(p), ec)) existing.push_back(p);
    }
    if (existing.empty()) return false;
    HRESULT init = OleInitialize(nullptr);
    const bool need_uninit = SUCCEEDED(init);
    auto* data = new FileDataObject(std::move(existing));
    auto* source = new FileDropSource();
    DWORD effect = DROPEFFECT_NONE;
    const DWORD allowed = copy ? DROPEFFECT_COPY : (DROPEFFECT_COPY | DROPEFFECT_LINK | DROPEFFECT_MOVE);
    HRESULT hr = DoDragDrop(data, source, allowed, &effect);
    data->Release();
    source->Release();
    if (need_uninit) OleUninitialize();
    return SUCCEEDED(hr) && effect != DROPEFFECT_NONE;
}

} // namespace cratesift::platform

#elif !defined(__APPLE__)

namespace cratesift::platform {
bool startFileDrag(void*, const std::vector<std::string>&, bool) {
    return false;
}
} // namespace cratesift::platform

#endif
