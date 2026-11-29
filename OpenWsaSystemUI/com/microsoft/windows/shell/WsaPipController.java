package com.microsoft.windows.shell;

import android.app.ActivityManager;
import android.app.PictureInPictureParams;
import android.content.Context;
import android.graphics.Rect;
import android.util.Slog;

import com.android.wm.shell.pip.phone.PhonePipMenuController;

import java.util.concurrent.CopyOnWriteArrayList;

/**
 * Clean, lightweight desktop PiP controller for OpenWSA.
 * Implements the exact contract invoked by WsaTaskManager without pulling in mobile wm.shell.pip bloat.
 */
public class WsaPipController {
    private static final String TAG = "OpenWsaPipController";
    private static final float DEFAULT_ASPECT_RATIO = 16.0f / 9.0f;
    private static final float DEFAULT_SIZE_PERCENT = 0.25f;
    private static final int MIN_EDGE_PX = 240;
    private static final int MARGIN_PX = 24;

    private final Context mContext;
    private final CopyOnWriteArrayList<PhonePipMenuController.Listener> mListeners = new CopyOnWriteArrayList<>();
    private volatile Integer mPipTaskId;
    private volatile Rect mPipBounds = new Rect();
    private volatile int mPipDisplayId = 0;

    public WsaPipController(Context context) {
        mContext = context;
    }

    public void addPipMenuListener(PhonePipMenuController.Listener listener) {
        if (listener != null && !mListeners.contains(listener)) {
            mListeners.add(listener);
        }
    }

    public float getDefaultPipAspectRatio() {
        return DEFAULT_ASPECT_RATIO;
    }

    public Rect getPipBoundsForDisplay(int displayId, int displayWidth, int displayHeight) {
        int dw = Math.max(displayWidth, 640);
        int dh = Math.max(displayHeight, 480);
        int w = Math.max(MIN_EDGE_PX, Math.round(dw * DEFAULT_SIZE_PERCENT));
        int h = Math.max(MIN_EDGE_PX, Math.round(w / DEFAULT_ASPECT_RATIO));
        if (h > dh / 2) {
            h = dh / 2;
            w = Math.round(h * DEFAULT_ASPECT_RATIO);
        }
        int right = Math.max(w, dw - MARGIN_PX);
        int bottom = Math.max(h, dh - MARGIN_PX);
        return new Rect(right - w, bottom - h, right, bottom);
    }

    public void attachAndUpdatePipMenu(ActivityManager.RunningTaskInfo taskInfo, Rect bounds, boolean isVisible) {
        if (taskInfo != null) {
            mPipTaskId = taskInfo.taskId;
        }
        if (bounds != null) {
            mPipBounds = new Rect(bounds);
        }
        Slog.v(TAG, "attachAndUpdatePipMenu taskId=" + mPipTaskId + " bounds=" + mPipBounds + " visible=" + isVisible);
    }

    public void updatePipMenuDisplayId(int displayId) {
        mPipDisplayId = displayId;
    }

    public void movePipMenu(Rect bounds) {
        if (bounds != null) {
            mPipBounds = new Rect(bounds);
        }
    }

    public void resetPipMenu() {
        mPipTaskId = null;
        mPipBounds = new Rect();
    }

    public void updatePipMenuActions(PictureInPictureParams params) {
        // Phase 5 hook for custom PiP controls
    }

    public Integer getPipTaskId() {
        return mPipTaskId;
    }

    public Rect getCurrentPipBounds() {
        return new Rect(mPipBounds);
    }

    public int getCurrentPipDisplayId() {
        return mPipDisplayId;
    }

    public void triggerExpand() {
        for (PhonePipMenuController.Listener l : mListeners) {
            try { l.onPipExpand(); } catch (Throwable ignored) {}
        }
    }

    public void triggerDismiss() {
        for (PhonePipMenuController.Listener l : mListeners) {
            try { l.onPipDismiss(); } catch (Throwable ignored) {}
        }
    }
}
