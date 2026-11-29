#include "OpenWsaTsfTextStore.h"
#include "../Common/ClientLog.h"

#include <algorithm>
#include <cstring>

namespace openwsa::client {

OpenWsaTsfTextStore::OpenWsaTsfTextStore(HWND hwnd, TsfCallbacks callbacks) noexcept
    : hwnd_(hwnd), callbacks_(std::move(callbacks)) {}

OpenWsaTsfTextStore::~OpenWsaTsfTextStore() noexcept {
    if (sink_) {
        sink_->Release();
        sink_ = nullptr;
    }
}

void OpenWsaTsfTextStore::Detach() noexcept {
    detached_ = true;
    if (inComposition_) {
        inComposition_ = false;
        if (callbacks_.onComposingText) {
            callbacks_.onComposingText(L"", 0);
        }
        if (callbacks_.onCompositionState) {
            callbacks_.onCompositionState(false);
        }
    }
    if (sink_) {
        sink_->Release();
        sink_ = nullptr;
    }
    hwnd_ = nullptr;
}

void OpenWsaTsfTextStore::ResetVirtualBuffer() noexcept {
    buffer_.clear();
    selStart_ = 0;
    selEnd_ = 0;
    compStart_ = 0;
    compEnd_ = 0;
    lastSentComp_.clear();
}

void OpenWsaTsfTextStore::NotifyLayoutChange() noexcept {
    if (detached_ || !sink_) {
        return;
    }
    if (lockType_ != 0) {
        pendingLayoutChange_ = true;
        return;
    }
    if ((sinkMask_ & TS_AS_LAYOUT_CHANGE) != 0) {
        sink_->OnLayoutChange(TS_LC_CHANGE, kViewCookie);
    }
}

void OpenWsaTsfTextStore::PushActiveCompositionToGuest() noexcept {
    if (detached_ || !inComposition_) {
        return;
    }
    const LONG len = static_cast<LONG>(buffer_.size());
    const LONG cs = (std::clamp)(compStart_, 0L, len);
    const LONG ce = (std::clamp)(compEnd_, cs, len);
    std::wstring active = (ce > cs) ? buffer_.substr(static_cast<size_t>(cs), static_cast<size_t>(ce - cs)) : buffer_;
    const int32_t relCursor = static_cast<int32_t>((std::clamp)(selEnd_ - cs, 0L, static_cast<LONG>(active.size())));
    if (active != lastSentComp_) {
        lastSentComp_ = active;
        if (callbacks_.onComposingText) {
            callbacks_.onComposingText(active, relCursor);
        }
    }
}

// ---- IUnknown ----
STDMETHODIMP OpenWsaTsfTextStore::QueryInterface(REFIID riid, void** ppvObj) {
    if (!ppvObj) return E_INVALIDARG;
    *ppvObj = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITextStoreACP)) {
        *ppvObj = static_cast<ITextStoreACP*>(this);
    } else if (IsEqualIID(riid, IID_ITfContextOwnerCompositionSink)) {
        *ppvObj = static_cast<ITfContextOwnerCompositionSink*>(this);
    } else {
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) OpenWsaTsfTextStore::AddRef() {
    return static_cast<ULONG>(InterlockedIncrement(&refCount_));
}

STDMETHODIMP_(ULONG) OpenWsaTsfTextStore::Release() {
    const LONG c = InterlockedDecrement(&refCount_);
    if (c == 0) {
        delete this;
    }
    return static_cast<ULONG>(c);
}

// ---- ITextStoreACP ----
STDMETHODIMP OpenWsaTsfTextStore::AdviseSink(REFIID riid, IUnknown* punk, DWORD dwMask) {
    if (!punk) return E_INVALIDARG;
    if (!IsEqualIID(riid, IID_ITextStoreACPSink)) return E_INVALIDARG;

    ITextStoreACPSink* newSink = nullptr;
    if (FAILED(punk->QueryInterface(IID_ITextStoreACPSink, reinterpret_cast<void**>(&newSink))) || !newSink) {
        return E_INVALIDARG;
    }
    if (sink_) {
        if (sink_ == newSink) {
            sinkMask_ = dwMask;
            newSink->Release();
            return S_OK;
        }
        newSink->Release();
        return CONNECT_E_ADVISELIMIT;
    }
    sink_ = newSink;
    sinkMask_ = dwMask;
    return S_OK;
}

STDMETHODIMP OpenWsaTsfTextStore::UnadviseSink(IUnknown* punk) {
    if (!punk || !sink_) return CONNECT_E_NOCONNECTION;
    ITextStoreACPSink* check = nullptr;
    if (SUCCEEDED(punk->QueryInterface(IID_ITextStoreACPSink, reinterpret_cast<void**>(&check))) && check) {
        const bool match = (check == sink_);
        check->Release();
        if (match) {
            sink_->Release();
            sink_ = nullptr;
            sinkMask_ = 0;
            return S_OK;
        }
    }
    return CONNECT_E_NOCONNECTION;
}

STDMETHODIMP OpenWsaTsfTextStore::RequestLock(DWORD dwLockFlags, HRESULT* phrSession) {
    if (!phrSession) return E_INVALIDARG;
    *phrSession = E_FAIL;
    if (detached_ || !sink_) return E_UNEXPECTED;

    if (lockType_ != 0) {
        if ((dwLockFlags & TS_LF_SYNC) != 0) {
            *phrSession = TS_E_SYNCHRONOUS;
            return S_OK;
        }
        pendingLock_ = true;
        pendingLockFlags_ = dwLockFlags;
        *phrSession = TS_S_ASYNC;
        return S_OK;
    }

    AddRef(); // Keep alive across sink callback
    lockType_ = dwLockFlags;
    *phrSession = sink_->OnLockGranted(dwLockFlags);
    lockType_ = 0;

    if (pendingLock_ && sink_ && !detached_) {
        const DWORD nextFlags = pendingLockFlags_;
        pendingLock_ = false;
        pendingLockFlags_ = 0;
        lockType_ = nextFlags;
        sink_->OnLockGranted(nextFlags);
        lockType_ = 0;
    }

    if (pendingLayoutChange_ && sink_ && !detached_) {
        pendingLayoutChange_ = false;
        if ((sinkMask_ & TS_AS_LAYOUT_CHANGE) != 0) {
            sink_->OnLayoutChange(TS_LC_CHANGE, kViewCookie);
        }
    }
    Release();
    return S_OK;
}

STDMETHODIMP OpenWsaTsfTextStore::GetStatus(TS_STATUS* pdcs) {
    if (!pdcs) return E_INVALIDARG;
    pdcs->dwDynamicFlags = 0;
    pdcs->dwStaticFlags = TS_SS_NOHIDDENTEXT;
    return S_OK;
}

STDMETHODIMP OpenWsaTsfTextStore::QueryInsert(
    LONG acpTestStart, LONG acpTestEnd, ULONG /*cch*/,
    LONG* pacpResultStart, LONG* pacpResultEnd) {
    if (!pacpResultStart || !pacpResultEnd) return E_INVALIDARG;
    const LONG len = static_cast<LONG>(buffer_.size());
    if (acpTestStart < 0 || acpTestStart > acpTestEnd || acpTestEnd > len) {
        return E_INVALIDARG;
    }
    *pacpResultStart = acpTestStart;
    *pacpResultEnd = acpTestEnd;
    return S_OK;
}

STDMETHODIMP OpenWsaTsfTextStore::GetSelection(
    ULONG ulIndex, ULONG ulCount, TS_SELECTION_ACP* pSelection, ULONG* pcFetched) {
    if (!pSelection || !pcFetched) return E_INVALIDARG;
    *pcFetched = 0;
    if (!HasReadLock()) return TS_E_NOLOCK;
    if (ulCount == 0) return S_OK;
    if (ulIndex != TF_DEFAULT_SELECTION && ulIndex != 0) return TS_E_NOSELECTION;

    pSelection[0].acpStart = selStart_;
    pSelection[0].acpEnd = selEnd_;
    pSelection[0].style.ase = TS_AE_END;
    pSelection[0].style.fInterimChar = FALSE;
    *pcFetched = 1;
    return S_OK;
}

STDMETHODIMP OpenWsaTsfTextStore::SetSelection(ULONG ulCount, const TS_SELECTION_ACP* pSelection) {
    if (!pSelection || ulCount == 0) return E_INVALIDARG;
    if (!HasWriteLock()) return TS_E_NOLOCK;

    const LONG len = static_cast<LONG>(buffer_.size());
    const LONG s = (std::clamp)(pSelection[0].acpStart, 0L, len);
    const LONG e = (std::clamp)(pSelection[0].acpEnd, s, len);
    selStart_ = s;
    selEnd_ = e;
    if (inComposition_) {
        PushActiveCompositionToGuest();
    }
    return S_OK;
}

STDMETHODIMP OpenWsaTsfTextStore::GetText(
    LONG acpStart, LONG acpEnd, WCHAR* pchPlain, ULONG cchPlainReq, ULONG* pcchPlainRet,
    TS_RUNINFO* prgRunInfo, ULONG cRunInfoReq, ULONG* pcRunInfoRet, LONG* pacpNext) {
    if (!HasReadLock()) return TS_E_NOLOCK;
    const LONG len = static_cast<LONG>(buffer_.size());
    if (acpStart < 0 || acpStart > len) return TS_E_INVALIDPOS;
    if (acpEnd == -1 || acpEnd > len) acpEnd = len;
    if (acpEnd < acpStart) return TS_E_INVALIDPOS;

    ULONG avail = static_cast<ULONG>(acpEnd - acpStart);
    ULONG toCopy = avail;
    if (pchPlain && cchPlainReq > 0) {
        toCopy = (std::min)(avail, cchPlainReq);
        if (toCopy > 0) {
            std::memcpy(pchPlain, buffer_.data() + acpStart, toCopy * sizeof(WCHAR));
        }
    } else if (!pchPlain) {
        toCopy = 0;
    }
    if (pcchPlainRet) *pcchPlainRet = toCopy;
    if (prgRunInfo && cRunInfoReq > 0) {
        prgRunInfo[0].uCount = toCopy;
        prgRunInfo[0].type = TS_RT_PLAIN;
        if (pcRunInfoRet) *pcRunInfoRet = (toCopy > 0) ? 1u : 0u;
    } else if (pcRunInfoRet) {
        *pcRunInfoRet = 0;
    }
    if (pacpNext) *pacpNext = acpStart + static_cast<LONG>(toCopy);
    return S_OK;
}

STDMETHODIMP OpenWsaTsfTextStore::SetText(
    DWORD /*dwFlags*/, LONG acpStart, LONG acpEnd, const WCHAR* pchText, ULONG cch, TS_TEXTCHANGE* pChange) {
    if (!HasWriteLock()) return TS_E_NOLOCK;
    const LONG len = static_cast<LONG>(buffer_.size());
    if (acpStart < 0 || acpStart > acpEnd || acpEnd > len) return TS_E_INVALIDPOS;

    std::wstring replacement;
    if (pchText && cch > 0) {
        replacement.assign(pchText, cch);
    }
    buffer_.replace(static_cast<size_t>(acpStart), static_cast<size_t>(acpEnd - acpStart), replacement);
    const LONG newEnd = acpStart + static_cast<LONG>(replacement.size());
    selStart_ = newEnd;
    selEnd_ = newEnd;
    if (pChange) {
        pChange->acpStart = acpStart;
        pChange->acpOldEnd = acpEnd;
        pChange->acpNewEnd = newEnd;
    }

    if (inComposition_) {
        compStart_ = 0;
        compEnd_ = static_cast<LONG>(buffer_.size());
        PushActiveCompositionToGuest();
    } else if (!replacement.empty()) {
        // Direct non-composition text insertion (e.g., Win+. Emoji panel, Win+H Voice Typing,
        // or full-width punctuation committed outside a TSF composition session).
        lastCommitTickMs_ = GetTickCount64();
        if (callbacks_.onCommitText) {
            callbacks_.onCommitText(replacement);
        }
        ResetVirtualBuffer();
    }
    return S_OK;
}

STDMETHODIMP OpenWsaTsfTextStore::InsertTextAtSelection(
    DWORD dwFlags, const WCHAR* pchText, ULONG cch, LONG* pacpStart, LONG* pacpEnd, TS_TEXTCHANGE* pChange) {
    if (!HasWriteLock()) return TS_E_NOLOCK;
    if ((dwFlags & TS_IAS_QUERYONLY) != 0) {
        if (pacpStart) *pacpStart = selStart_;
        if (pacpEnd) *pacpEnd = selEnd_;
        return S_OK;
    }
    const LONG start = selStart_;
    const LONG end = selEnd_;
    TS_TEXTCHANGE tc{};
    const HRESULT hr = SetText(0, start, end, pchText, cch, &tc);
    if (FAILED(hr)) return hr;
    if (pacpStart) *pacpStart = tc.acpStart;
    if (pacpEnd) *pacpEnd = tc.acpNewEnd;
    if (pChange) *pChange = tc;
    return S_OK;
}

STDMETHODIMP OpenWsaTsfTextStore::GetFormattedText(LONG, LONG, IDataObject**) { return E_NOTIMPL; }
STDMETHODIMP OpenWsaTsfTextStore::GetEmbedded(LONG, REFGUID, REFIID, IUnknown**) { return E_NOTIMPL; }
STDMETHODIMP OpenWsaTsfTextStore::QueryInsertEmbedded(const GUID*, const FORMATETC*, BOOL* pfInsertable) {
    if (pfInsertable) *pfInsertable = FALSE;
    return S_OK;
}
STDMETHODIMP OpenWsaTsfTextStore::InsertEmbedded(DWORD, LONG, LONG, IDataObject*, TS_TEXTCHANGE*) { return E_NOTIMPL; }
STDMETHODIMP OpenWsaTsfTextStore::InsertEmbeddedAtSelection(DWORD, IDataObject*, LONG*, LONG*, TS_TEXTCHANGE*) { return E_NOTIMPL; }
STDMETHODIMP OpenWsaTsfTextStore::RequestSupportedAttrs(DWORD, ULONG, const TS_ATTRID*) { return S_OK; }
STDMETHODIMP OpenWsaTsfTextStore::RequestAttrsAtPosition(LONG, ULONG, const TS_ATTRID*, DWORD) { return S_OK; }
STDMETHODIMP OpenWsaTsfTextStore::RequestAttrsTransitioningAtPosition(LONG, ULONG, const TS_ATTRID*, DWORD) { return S_OK; }
STDMETHODIMP OpenWsaTsfTextStore::FindNextAttrTransition(LONG, LONG, ULONG, const TS_ATTRID*, DWORD, LONG* pacpNext, BOOL* pfFound, LONG* plFoundOffset) {
    if (pacpNext) *pacpNext = 0;
    if (pfFound) *pfFound = FALSE;
    if (plFoundOffset) *plFoundOffset = 0;
    return S_OK;
}
STDMETHODIMP OpenWsaTsfTextStore::RetrieveRequestedAttrs(ULONG, TS_ATTRVAL*, ULONG* pcFetched) {
    if (pcFetched) *pcFetched = 0;
    return S_OK;
}

STDMETHODIMP OpenWsaTsfTextStore::GetEndACP(LONG* pacp) {
    if (!pacp) return E_INVALIDARG;
    if (!HasReadLock()) return TS_E_NOLOCK;
    *pacp = static_cast<LONG>(buffer_.size());
    return S_OK;
}

STDMETHODIMP OpenWsaTsfTextStore::GetActiveView(TsViewCookie* pvcView) {
    if (!pvcView) return E_INVALIDARG;
    *pvcView = kViewCookie;
    return S_OK;
}

STDMETHODIMP OpenWsaTsfTextStore::GetACPFromPoint(TsViewCookie vcView, const POINT*, DWORD, LONG* pacp) {
    if (vcView != kViewCookie) return E_INVALIDARG;
    if (!pacp) return E_INVALIDARG;
    if (!HasReadLock()) return TS_E_NOLOCK;
    *pacp = selEnd_;
    return S_OK;
}

STDMETHODIMP OpenWsaTsfTextStore::GetTextExt(
    TsViewCookie vcView, LONG /*acpStart*/, LONG /*acpEnd*/, RECT* prc, BOOL* pfClipped) {
    if (vcView != kViewCookie || !prc || !pfClipped) return E_INVALIDARG;
    if (!HasReadLock()) return TS_E_NOLOCK;
    *pfClipped = FALSE;
    RECT rc{};
    if (callbacks_.getCaretScreenRect && callbacks_.getCaretScreenRect(rc)) {
        *prc = rc;
        return S_OK;
    }
    if (hwnd_ && GetWindowRect(hwnd_, &rc)) {
        prc->left = rc.left + 80;
        prc->top = rc.top + 80;
        prc->right = prc->left + 2;
        prc->bottom = prc->top + 22;
        return S_OK;
    }
    return E_FAIL;
}

STDMETHODIMP OpenWsaTsfTextStore::GetScreenExt(TsViewCookie vcView, RECT* prc) {
    if (vcView != kViewCookie || !prc) return E_INVALIDARG;
    if (callbacks_.getWindowScreenRect && callbacks_.getWindowScreenRect(*prc)) {
        return S_OK;
    }
    if (hwnd_ && GetWindowRect(hwnd_, prc)) {
        return S_OK;
    }
    return E_FAIL;
}

STDMETHODIMP OpenWsaTsfTextStore::GetWnd(TsViewCookie vcView, HWND* phwnd) {
    if (vcView != kViewCookie || !phwnd) return E_INVALIDARG;
    *phwnd = hwnd_;
    return S_OK;
}

// ---- ITfContextOwnerCompositionSink ----
STDMETHODIMP OpenWsaTsfTextStore::OnStartComposition(ITfCompositionView* pComposition, BOOL* pfOk) {
    if (pfOk) *pfOk = TRUE;
    inComposition_ = true;
    compStart_ = 0;
    compEnd_ = static_cast<LONG>(buffer_.size());
    lastSentComp_.clear();
    if (pComposition) {
        ITfRange* range = nullptr;
        if (SUCCEEDED(pComposition->GetRange(&range)) && range) {
            ITfRangeACP* acp = nullptr;
            if (SUCCEEDED(range->QueryInterface(IID_ITfRangeACP, reinterpret_cast<void**>(&acp))) && acp) {
                LONG s = 0, l = 0;
                if (SUCCEEDED(acp->GetExtent(&s, &l))) {
                    compStart_ = (std::max)(0L, s);
                    compEnd_ = compStart_ + (std::max)(0L, l);
                }
                acp->Release();
            }
            range->Release();
        }
    }
    if (callbacks_.onCompositionState) {
        callbacks_.onCompositionState(true);
    }
    return S_OK;
}

STDMETHODIMP OpenWsaTsfTextStore::OnUpdateComposition(ITfCompositionView* pComposition, ITfRange* pRangeNew) {
    ITfRange* target = pRangeNew;
    ITfRange* owned = nullptr;
    if (!target && pComposition && SUCCEEDED(pComposition->GetRange(&owned))) {
        target = owned;
    }
    if (target) {
        ITfRangeACP* acp = nullptr;
        if (SUCCEEDED(target->QueryInterface(IID_ITfRangeACP, reinterpret_cast<void**>(&acp))) && acp) {
            LONG s = 0, l = 0;
            if (SUCCEEDED(acp->GetExtent(&s, &l))) {
                compStart_ = (std::max)(0L, s);
                compEnd_ = compStart_ + (std::max)(0L, l);
            }
            acp->Release();
        }
    }
    if (owned) owned->Release();
    PushActiveCompositionToGuest();
    return S_OK;
}

STDMETHODIMP OpenWsaTsfTextStore::OnEndComposition(ITfCompositionView* /*pComposition*/) {
    const bool hadBuffer = !buffer_.empty();
    const std::wstring committed = buffer_;
    inComposition_ = false;
    ResetVirtualBuffer();

    if (hadBuffer) {
        lastCommitTickMs_ = GetTickCount64();
        if (callbacks_.onCommitText) {
            callbacks_.onCommitText(committed);
        }
    } else {
        // Composition was cancelled or backspaced completely empty -> clear Android inline span.
        if (callbacks_.onComposingText) {
            callbacks_.onComposingText(L"", 0);
        }
    }
    if (callbacks_.onCompositionState) {
        callbacks_.onCompositionState(false);
    }
    return S_OK;
}

// ---- OpenWsaTsfManager ----
bool OpenWsaTsfManager::Init() noexcept {
    if (threadMgr_) {
        return true;
    }
    HRESULT hr = CoCreateInstance(
        CLSID_TF_ThreadMgr,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_ITfThreadMgr,
        reinterpret_cast<void**>(&threadMgr_));
    if (FAILED(hr) || !threadMgr_) {
        LogClientMessage(L"TSF: CoCreateInstance(CLSID_TF_ThreadMgr) failed hr=0x%08lX", static_cast<unsigned long>(hr));
        threadMgr_ = nullptr;
        return false;
    }
    hr = threadMgr_->Activate(&clientId_);
    if (FAILED(hr)) {
        LogClientMessage(L"TSF: ITfThreadMgr::Activate failed hr=0x%08lX", static_cast<unsigned long>(hr));
        threadMgr_->Release();
        threadMgr_ = nullptr;
        clientId_ = TF_CLIENTID_NULL;
        return false;
    }
    LogClientMessage(L"TSF: native Windows COM Text Services Framework active (clientId=%lu)", static_cast<unsigned long>(clientId_));
    return true;
}

void OpenWsaTsfManager::Shutdown() noexcept {
    if (threadMgr_) {
        if (clientId_ != TF_CLIENTID_NULL) {
            threadMgr_->Deactivate();
            clientId_ = TF_CLIENTID_NULL;
        }
        threadMgr_->Release();
        threadMgr_ = nullptr;
    }
}

std::shared_ptr<TsfWindowContext> OpenWsaTsfManager::AttachWindow(HWND hwnd, TsfCallbacks callbacks) noexcept {
    if (!IsReady() || !hwnd) {
        return nullptr;
    }
    auto ctx = std::make_shared<TsfWindowContext>();
    HRESULT hr = threadMgr_->CreateDocumentMgr(&ctx->docMgr);
    if (FAILED(hr) || !ctx->docMgr) {
        return nullptr;
    }
    ctx->store = new OpenWsaTsfTextStore(hwnd, std::move(callbacks));
    hr = ctx->docMgr->CreateContext(
        clientId_,
        0,
        static_cast<ITextStoreACP*>(ctx->store),
        &ctx->context,
        &ctx->editCookie);
    if (FAILED(hr) || !ctx->context) {
        ctx->store->Release();
        ctx->store = nullptr;
        ctx->docMgr->Release();
        ctx->docMgr = nullptr;
        return nullptr;
    }
    hr = ctx->docMgr->Push(ctx->context);
    if (FAILED(hr)) {
        ctx->context->Release();
        ctx->context = nullptr;
        ctx->store->Release();
        ctx->store = nullptr;
        ctx->docMgr->Release();
        ctx->docMgr = nullptr;
        return nullptr;
    }
    threadMgr_->AssociateFocus(hwnd, ctx->docMgr, &ctx->prevAssocDocMgr);
    return ctx;
}

void OpenWsaTsfManager::DetachWindow(HWND hwnd, const std::shared_ptr<TsfWindowContext>& ctx) noexcept {
    if (!ctx) return;
    if (ctx->store) {
        ctx->store->Detach();
    }
    if (threadMgr_ && hwnd) {
        ITfDocumentMgr* unused = nullptr;
        threadMgr_->AssociateFocus(hwnd, ctx->prevAssocDocMgr, &unused);
        if (unused) unused->Release();
    }
    if (ctx->prevAssocDocMgr) {
        ctx->prevAssocDocMgr->Release();
        ctx->prevAssocDocMgr = nullptr;
    }
    if (ctx->docMgr) {
        ctx->docMgr->Pop(TF_POPF_ALL);
    }
    if (ctx->context) {
        ctx->context->Release();
        ctx->context = nullptr;
    }
    if (ctx->docMgr) {
        ctx->docMgr->Release();
        ctx->docMgr = nullptr;
    }
    if (ctx->store) {
        ctx->store->Release();
        ctx->store = nullptr;
    }
}

void OpenWsaTsfManager::FocusWindow(const std::shared_ptr<TsfWindowContext>& ctx) noexcept {
    if (!IsReady()) return;
    threadMgr_->SetFocus((ctx && ctx->docMgr) ? ctx->docMgr : nullptr);
}

} // namespace openwsa::client
