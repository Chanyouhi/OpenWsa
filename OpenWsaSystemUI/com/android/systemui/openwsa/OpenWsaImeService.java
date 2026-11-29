package com.android.systemui.openwsa;

import android.content.Context;
import android.graphics.Matrix;
import android.graphics.RectF;
import android.hardware.display.DisplayManager;
import android.inputmethodservice.InputMethodService;
import android.os.Handler;
import android.os.Looper;
import android.util.Slog;
import android.view.Display;
import android.view.inputmethod.CursorAnchorInfo;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;

import java.lang.reflect.Method;
import java.util.List;

/**
 * Clean-room open-source desktop InputMethodService for OpenWSA (zero librcm.so).
 * Uses a SINGLE process-persistent AF_VSOCK "TSF" channel (zero zombie sockets across
 * display switches) and pure event-driven CursorAnchorInfo reporting with wsaDisplayId routing.
 */
public final class OpenWsaImeService extends InputMethodService {
    private static final String TAG = "OpenWsaIme";
    private static final Object sChLock = new Object();
    private static volatile OpenWsaVsockChannel sTsfCh;
    private static volatile OpenWsaImeService sActive;

    private final Handler mMain = new Handler(Looper.getMainLooper());
    private final Runnable mRetryCursorOnce = this::requestCursorUpdatesSafe;
    private int mControlSeq = 1;

    private static OpenWsaVsockChannel ensureSharedChannel() {
        synchronized (sChLock) {
            if (sTsfCh == null) {
                sTsfCh = new OpenWsaVsockChannel("TSF", new OpenWsaVsockChannel.MessageListener() {
                    @Override
                    public void onMessage(OpenWsaVsockChannel ch, OpenWsaProto.ApiMsg msg) {
                        OpenWsaImeService active = sActive;
                        if (active != null) {
                            active.handleTsf(ch, msg);
                        } else if (!msg.isReply && msg.payload != null) {
                            List<OpenWsaProto.Field> fields = OpenWsaProto.parse(msg.payload);
                            int msgType = (int) OpenWsaProto.getVarint(fields, 1, 0);
                            byte[] rep = new OpenWsaProto.Writer().tagVarint(1, msgType).toByteArray();
                            ch.sendReply(msg.callId, 0, rep);
                        }
                    }
                });
                sTsfCh.start();
                Slog.i(TAG, "OpenWsaImeService persistent singleton AF_VSOCK TSF channel started");
            }
            return sTsfCh;
        }
    }

    @Override
    public void onCreate() {
        super.onCreate();
        sActive = this;
        ensureSharedChannel();
        Slog.i(TAG, "OpenWsaImeService attached to singleton TSF channel");
    }

    @Override
    public void onDestroy() {
        mMain.removeCallbacks(mRetryCursorOnce);
        if (sActive == this) {
            sActive = null;
        }
        // Keep sTsfCh alive across display switches so zero zombie sockets are created or torn down!
        super.onDestroy();
    }

    @Override
    public boolean onEvaluateInputViewShown() {
        return false; // Desktop: Windows owns the IME candidate UI
    }

    private long resolveCurrentWsaDisplayId() {
        try {
            Display d = getDisplay();
            if (d == null) {
                DisplayManager dm = (DisplayManager) getSystemService(Context.DISPLAY_SERVICE);
                if (dm != null) d = dm.getDisplay(Display.DEFAULT_DISPLAY);
            }
            if (d != null) {
                Method getAddr = Display.class.getMethod("getAddress");
                Object addr = getAddr.invoke(d);
                if (addr != null) {
                    Method getPhys = addr.getClass().getMethod("getPhysicalDisplayId");
                    Object res = getPhys.invoke(addr);
                    if (res instanceof Long && ((Long) res) != 0L) {
                        return (Long) res;
                    }
                }
            }
        } catch (Throwable ignored) {}
        return 0L;
    }

    @Override
    public void onStartInput(EditorInfo attribute, boolean restarting) {
        super.onStartInput(attribute, restarting);
        sActive = this;
        mMain.removeCallbacks(mRetryCursorOnce);
        int dispId = 0;
        try {
            if (getDisplay() != null) dispId = getDisplay().getDisplayId();
        } catch (Throwable ignored) {}
        Slog.i(TAG, "onStartInput pkg=" + (attribute != null ? attribute.packageName : "null")
                + " inputType=0x" + Integer.toHexString(attribute != null ? attribute.inputType : 0)
                + " imeDisp=" + dispId + " restarting=" + restarting);
        sendFocus(mControlSeq++, attribute != null ? attribute.initialSelStart : 0,
                attribute != null ? attribute.initialSelEnd : 0);
        // Event-driven: if MONITOR subscribes immediately, do NOT schedule any timer/polling!
        if (!requestCursorUpdatesSafe() && attribute != null && attribute.inputType != 0) {
            mMain.postDelayed(mRetryCursorOnce, 120);
        }
    }

    @Override
    public void onStartInputView(EditorInfo info, boolean restarting) {
        super.onStartInputView(info, restarting);
        requestCursorUpdatesSafe();
    }

    @Override
    public void onFinishInput() {
        super.onFinishInput();
        mMain.removeCallbacks(mRetryCursorOnce);
        sendFocus(0, 0, 0);
    }

    private boolean requestCursorUpdatesSafe() {
        try {
            InputConnection ic = getCurrentInputConnection();
            if (ic != null) {
                // ALWAYS keep CURSOR_UPDATE_MONITOR set so Android pushes every caret move event-driven!
                int mode = InputConnection.CURSOR_UPDATE_IMMEDIATE | InputConnection.CURSOR_UPDATE_MONITOR;
                boolean ok = ic.requestCursorUpdates(mode);
                if (!ok) {
                    int filters = InputConnection.CURSOR_UPDATE_FILTER_INSERTION_MARKER
                            | InputConnection.CURSOR_UPDATE_FILTER_EDITOR_BOUNDS
                            | InputConnection.CURSOR_UPDATE_FILTER_CHARACTER_BOUNDS;
                    try {
                        ok = ic.requestCursorUpdates(mode, filters);
                    } catch (Throwable t) {
                        Slog.w(TAG, "requestCursorUpdates(mode,filters) threw", t);
                    }
                }
                Slog.i(TAG, "requestCursorUpdates(IMMEDIATE|MONITOR) -> " + ok);
                return ok;
            }
        } catch (Throwable t) {
            Slog.w(TAG, "requestCursorUpdatesSafe failed", t);
        }
        return false;
    }

    @Override
    public void onUpdateCursorAnchorInfo(CursorAnchorInfo info) {
        super.onUpdateCursorAnchorInfo(info);
        OpenWsaVsockChannel ch = sTsfCh;
        if (info == null || ch == null || !ch.isConnected()) return;
        try {
            float lx = info.getInsertionMarkerHorizontal();
            float ly = info.getInsertionMarkerBottom();
            if (Float.isNaN(lx) || Float.isNaN(ly)) {
                RectF cb = info.getCharacterBounds(0);
                if (cb != null) {
                    lx = cb.left;
                    ly = cb.bottom;
                } else {
                    android.view.inputmethod.EditorBoundsInfo ebi = info.getEditorBoundsInfo();
                    RectF eb = (ebi != null) ? ebi.getEditorBounds() : null;
                    if (eb != null && !eb.isEmpty()) {
                        lx = eb.left + 8f;
                        ly = eb.bottom;
                    } else {
                        lx = 0f;
                        ly = 24f;
                    }
                }
            }
            float[] pt = new float[] { lx, ly };
            Matrix m = info.getMatrix();
            if (m != null) {
                m.mapPoints(pt);
            }
            long wsaDispId = resolveCurrentWsaDisplayId();
            Slog.i(TAG, "onUpdateCursorAnchorInfo disp=" + wsaDispId + " local=(" + lx + "," + ly + ") mapped=(" + pt[0] + "," + pt[1] + ")");
            if (!Float.isNaN(pt[0]) && !Float.isNaN(pt[1]) && pt[0] >= 0f && pt[1] >= 0f) {
                sendCursorLocation(wsaDispId, pt[0], pt[1]);
            }
        } catch (Throwable t) {
            Slog.w(TAG, "onUpdateCursorAnchorInfo failed", t);
        }
    }

    private void sendCursorLocation(long wsaDispId, float x, float y) {
        OpenWsaVsockChannel ch = sTsfCh;
        if (ch == null || !ch.isConnected()) return;
        // RcmServer TSF fn==9: SetClientCursorLocationRequest { 1: float x, 2: float y, 3: uint64 wsaDisplayId }
        OpenWsaProto.Writer w = new OpenWsaProto.Writer()
                .tagFloat(1, x)
                .tagFloat(2, y);
        if (wsaDispId != 0L) {
            w.tagVarint(3, wsaDispId);
        }
        byte[] msg = new OpenWsaProto.Writer()
                .tagVarint(1, 7)
                .tagBytes(9, w.toByteArray())
                .toByteArray();
        ch.sendCall(msg);
    }

    @Override
    public void onUpdateSelection(int oldSelStart, int oldSelEnd, int newSelStart, int newSelEnd,
                                  int candidatesStart, int candidatesEnd) {
        super.onUpdateSelection(oldSelStart, oldSelEnd, newSelStart, newSelEnd, candidatesStart, candidatesEnd);
        OpenWsaVsockChannel ch = sTsfCh;
        if (ch == null || !ch.isConnected()) return;
        byte[] range = new OpenWsaProto.Writer()
                .tagVarint(1, Math.max(0, newSelStart))
                .tagVarint(2, Math.max(0, newSelEnd))
                .toByteArray();
        byte[] req = new OpenWsaProto.Writer().tagBytes(1, range).toByteArray();
        byte[] msg = new OpenWsaProto.Writer().tagVarint(1, 2).tagBytes(4, req).toByteArray();
        ch.sendCall(msg);
    }

    private void sendFocus(int controlId, int selBegin, int selEnd) {
        OpenWsaVsockChannel ch = sTsfCh;
        if (ch == null || !ch.isConnected()) return;
        byte[] range = new OpenWsaProto.Writer()
                .tagVarint(1, Math.max(0, selBegin))
                .tagVarint(2, Math.max(0, selEnd))
                .toByteArray();
        byte[] txtReq = new OpenWsaProto.Writer()
                .tagVarint(1, controlId)
                .tagBytes(4, range)
                .toByteArray();
        byte[] focusReq = new OpenWsaProto.Writer()
                .tagBytes(3, txtReq)
                .tagVarint(4, controlId)
                .toByteArray();
        byte[] msg = new OpenWsaProto.Writer().tagVarint(1, 3).tagBytes(5, focusReq).toByteArray();
        ch.sendCall(msg);
    }

    private void handleTsf(OpenWsaVsockChannel ch, OpenWsaProto.ApiMsg msg) {
        if (msg.isReply || msg.payload == null) return;
        List<OpenWsaProto.Field> fields = OpenWsaProto.parse(msg.payload);
        int msgType = (int) OpenWsaProto.getVarint(fields, 1, 0);
        if (msgType == 4) { // SetRemoteTextRequest { 6: { 3: text } }
            byte[] req = OpenWsaProto.getBytes(fields, 6);
            if (req != null) {
                String text = OpenWsaProto.getString(OpenWsaProto.parse(req), 3, "");
                if (!text.isEmpty()) {
                    mMain.post(() -> {
                        InputConnection ic = getCurrentInputConnection();
                        if (ic != null) {
                            ic.commitText(text, 1);
                        }
                    });
                }
            }
        } else if (msgType == 8) { // SetRemoteComposingRequest { 10: { 1: text, 2: cursorPos } }
            byte[] req = OpenWsaProto.getBytes(fields, 10);
            if (req != null) {
                List<OpenWsaProto.Field> rf = OpenWsaProto.parse(req);
                String text = OpenWsaProto.getString(rf, 1, "");
                mMain.post(() -> {
                    InputConnection ic = getCurrentInputConnection();
                    if (ic != null) {
                        if (text.isEmpty()) {
                            ic.setComposingText("", 1);
                            ic.finishComposingText();
                        } else {
                            ic.setComposingText(text, 1);
                        }
                    }
                });
            }
        }
        byte[] rep = new OpenWsaProto.Writer().tagVarint(1, msgType).toByteArray();
        ch.sendReply(msg.callId, 0, rep);
    }
}
