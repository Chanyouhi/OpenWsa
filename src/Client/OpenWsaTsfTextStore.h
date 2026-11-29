#pragma once

#include <Windows.h>
#include <msctf.h>
#include <olectl.h>
#include <textstor.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace openwsa::client {

struct TsfCallbacks {
    // Returns exact caret rectangle in Windows SCREEN coordinates (DPI-aware).
    std::function<bool(RECT& outScreenRect)> getCaretScreenRect;
    // Returns client content rectangle in Windows SCREEN coordinates.
    std::function<bool(RECT& outScreenRect)> getWindowScreenRect;
    // Live inline composing text (empty string clears composing span).
    std::function<void(const std::wstring& compText, int32_t cursorPos)> onComposingText;
    // Final committed text (replaces active composing span or inserts at caret).
    std::function<void(const std::wstring& committedText)> onCommitText;
    // Notifies host/Android when TSF composition starts or ends.
    std::function<void(bool composing)> onCompositionState;
};

// Clean-room Windows COM TSF TextStore (ITfTextStoreACP + ITfContextOwnerCompositionSink)
// for OpenWSA Android windows. Gives Win11 Microsoft Pinyin, Sogou, WeChat IME, Rime,
// Japanese/Korean IMEs, Win+. Emoji Panel, and Win+H Voice Typing native caret anchoring
// and inline composing directly inside Android text fields without a legacy IMM32 floating box.
class OpenWsaTsfTextStore final : public ITextStoreACP, public ITfContextOwnerCompositionSink {
public:
    OpenWsaTsfTextStore(HWND hwnd, TsfCallbacks callbacks) noexcept;
    ~OpenWsaTsfTextStore() noexcept;

    void Detach() noexcept;
    void NotifyLayoutChange() noexcept;
    void ResetVirtualBuffer() noexcept;

    bool IsInComposition() const noexcept { return inComposition_; }
    uint64_t LastCommitTickMs() const noexcept { return lastCommitTickMs_; }

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITextStoreACP
    STDMETHODIMP AdviseSink(REFIID riid, IUnknown* punk, DWORD dwMask) override;
    STDMETHODIMP UnadviseSink(IUnknown* punk) override;
    STDMETHODIMP RequestLock(DWORD dwLockFlags, HRESULT* phrSession) override;
    STDMETHODIMP GetStatus(TS_STATUS* pdcs) override;
    STDMETHODIMP QueryInsert(LONG acpTestStart, LONG acpTestEnd, ULONG cch, LONG* pacpResultStart, LONG* pacpResultEnd) override;
    STDMETHODIMP GetSelection(ULONG ulIndex, ULONG ulCount, TS_SELECTION_ACP* pSelection, ULONG* pcFetched) override;
    STDMETHODIMP SetSelection(ULONG ulCount, const TS_SELECTION_ACP* pSelection) override;
    STDMETHODIMP GetText(LONG acpStart, LONG acpEnd, WCHAR* pchPlain, ULONG cchPlainReq, ULONG* pcchPlainRet,
                         TS_RUNINFO* prgRunInfo, ULONG cRunInfoReq, ULONG* pcRunInfoRet, LONG* pacpNext) override;
    STDMETHODIMP SetText(DWORD dwFlags, LONG acpStart, LONG acpEnd, const WCHAR* pchText, ULONG cch, TS_TEXTCHANGE* pChange) override;
    STDMETHODIMP GetFormattedText(LONG acpStart, LONG acpEnd, IDataObject** ppDataObject) override;
    STDMETHODIMP GetEmbedded(LONG acpPos, REFGUID rguidService, REFIID riid, IUnknown** ppunk) override;
    STDMETHODIMP QueryInsertEmbedded(const GUID* pguidService, const FORMATETC* pFormatEtc, BOOL* pfInsertable) override;
    STDMETHODIMP InsertEmbedded(DWORD dwFlags, LONG acpStart, LONG acpEnd, IDataObject* pDataObject, TS_TEXTCHANGE* pChange) override;
    STDMETHODIMP InsertTextAtSelection(DWORD dwFlags, const WCHAR* pchText, ULONG cch, LONG* pacpStart, LONG* pacpEnd, TS_TEXTCHANGE* pChange) override;
    STDMETHODIMP InsertEmbeddedAtSelection(DWORD dwFlags, IDataObject* pDataObject, LONG* pacpStart, LONG* pacpEnd, TS_TEXTCHANGE* pChange) override;
    STDMETHODIMP RequestSupportedAttrs(DWORD dwFlags, ULONG cFilterAttrs, const TS_ATTRID* paFilterAttrs) override;
    STDMETHODIMP RequestAttrsAtPosition(LONG acpPos, ULONG cFilterAttrs, const TS_ATTRID* paFilterAttrs, DWORD dwFlags) override;
    STDMETHODIMP RequestAttrsTransitioningAtPosition(LONG acpPos, ULONG cFilterAttrs, const TS_ATTRID* paFilterAttrs, DWORD dwFlags) override;
    STDMETHODIMP FindNextAttrTransition(LONG acpStart, LONG acpHalt, ULONG cFilterAttrs, const TS_ATTRID* paFilterAttrs, DWORD dwFlags,
                                        LONG* pacpNext, BOOL* pfFound, LONG* plFoundOffset) override;
    STDMETHODIMP RetrieveRequestedAttrs(ULONG ulCount, TS_ATTRVAL* paAttrVals, ULONG* pcFetched) override;
    STDMETHODIMP GetEndACP(LONG* pacp) override;
    STDMETHODIMP GetActiveView(TsViewCookie* pvcView) override;
    STDMETHODIMP GetACPFromPoint(TsViewCookie vcView, const POINT* ptScreen, DWORD dwFlags, LONG* pacp) override;
    STDMETHODIMP GetTextExt(TsViewCookie vcView, LONG acpStart, LONG acpEnd, RECT* prc, BOOL* pfClipped) override;
    STDMETHODIMP GetScreenExt(TsViewCookie vcView, RECT* prc) override;
    STDMETHODIMP GetWnd(TsViewCookie vcView, HWND* phwnd) override;

    // ITfContextOwnerCompositionSink
    STDMETHODIMP OnStartComposition(ITfCompositionView* pComposition, BOOL* pfOk) override;
    STDMETHODIMP OnUpdateComposition(ITfCompositionView* pComposition, ITfRange* pRangeNew) override;
    STDMETHODIMP OnEndComposition(ITfCompositionView* pComposition) override;

private:
    static constexpr TsViewCookie kViewCookie = 1;

    bool HasReadLock() const noexcept { return (lockType_ & TS_LF_READ) == TS_LF_READ; }
    bool HasWriteLock() const noexcept { return (lockType_ & TS_LF_READWRITE) == TS_LF_READWRITE; }
    void PushActiveCompositionToGuest() noexcept;

    volatile LONG refCount_ = 1;
    HWND hwnd_ = nullptr;
    TsfCallbacks callbacks_;
    bool detached_ = false;

    ITextStoreACPSink* sink_ = nullptr;
    DWORD sinkMask_ = 0;
    DWORD lockType_ = 0;
    bool pendingLock_ = false;
    DWORD pendingLockFlags_ = 0;
    bool pendingLayoutChange_ = false;

    std::wstring buffer_;
    LONG selStart_ = 0;
    LONG selEnd_ = 0;
    bool inComposition_ = false;
    LONG compStart_ = 0;
    LONG compEnd_ = 0;
    std::wstring lastSentComp_;
    uint64_t lastCommitTickMs_ = 0;
};

struct TsfWindowContext {
    ITfDocumentMgr* docMgr = nullptr;
    ITfContext* context = nullptr;
    OpenWsaTsfTextStore* store = nullptr;
    TfEditCookie editCookie = TF_INVALID_EDIT_COOKIE;
    ITfDocumentMgr* prevAssocDocMgr = nullptr;
};

// Per-UI-thread COM TSF manager (must be initialized & destroyed on DisplayHost's STA UI thread).
class OpenWsaTsfManager final {
public:
    OpenWsaTsfManager() noexcept = default;
    ~OpenWsaTsfManager() noexcept { Shutdown(); }

    bool Init() noexcept;
    void Shutdown() noexcept;
    bool IsReady() const noexcept { return threadMgr_ != nullptr && clientId_ != TF_CLIENTID_NULL; }

    std::shared_ptr<TsfWindowContext> AttachWindow(HWND hwnd, TsfCallbacks callbacks) noexcept;
    void DetachWindow(HWND hwnd, const std::shared_ptr<TsfWindowContext>& ctx) noexcept;
    void FocusWindow(const std::shared_ptr<TsfWindowContext>& ctx) noexcept;

private:
    ITfThreadMgr* threadMgr_ = nullptr;
    TfClientId clientId_ = TF_CLIENTID_NULL;
};

} // namespace openwsa::client
