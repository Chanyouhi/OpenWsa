package com.android.systemui.openwsa;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.media.AudioManager;
import android.media.IAudioService;
import android.media.IVolumeController;
import android.os.ServiceManager;
import android.os.SystemClock;
import android.util.Slog;

/**
 * Bidirectional Android <-> Windows "Absolute Volume" controller.
 * - Registers IVolumeController (for hardware volume keys / Volume UI) AND
 *   a BroadcastReceiver for VOLUME_CHANGED_ACTION / STREAM_MUTE_CHANGED_ACTION
 *   (so dragging the slider in Android Settings -> Sound & vibration also syncs!).
 * - Paired with AudioService's full-scale 0 dB STREAM_MUSIC output patch so Windows
 *   Master Volume remains the sole real gain stage with ZERO double attenuation.
 */
public final class OpenWsaVolumeController extends IVolumeController.Stub {
    private static final String TAG = "OpenWsaVolume";
    private static final String ACTION_VOLUME_CHANGED = "android.media.VOLUME_CHANGED_ACTION";
    private static final String ACTION_STREAM_MUTE_CHANGED = "android.media.STREAM_MUTE_CHANGED_ACTION";
    private static final String EXTRA_VOLUME_STREAM_TYPE = "android.media.EXTRA_VOLUME_STREAM_TYPE";

    public interface Listener {
        void onAndroidVolumeChanged(int percent, boolean muted);
    }

    private final Context mContext;
    private final AudioManager mAudioManager;
    private volatile Listener mListener;
    private volatile long mLastHostApplyMs = 0L;
    private volatile int mLastReportedPct = -1;
    private volatile boolean mLastReportedMuted = false;

    private final BroadcastReceiver mVolumeReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (intent == null) {
                return;
            }
            int streamType = intent.getIntExtra(EXTRA_VOLUME_STREAM_TYPE, -1);
            if (streamType != AudioManager.STREAM_MUSIC) {
                return;
            }
            notifyHostIfUserInitiated("broadcast:" + intent.getAction());
        }
    };

    public OpenWsaVolumeController(Context context) {
        mContext = context;
        mAudioManager = (AudioManager) context.getSystemService(Context.AUDIO_SERVICE);
    }

    public void start(Listener listener) {
        mListener = listener;
        try {
            IAudioService audio = IAudioService.Stub.asInterface(
                    ServiceManager.getService(Context.AUDIO_SERVICE));
            if (audio != null) {
                audio.setVolumeController(this);
                Slog.i(TAG, "Registered IVolumeController with AudioService");
            }
        } catch (Throwable t) {
            Slog.w(TAG, "Failed to register IVolumeController", t);
        }

        try {
            IntentFilter filter = new IntentFilter();
            filter.addAction(ACTION_VOLUME_CHANGED);
            filter.addAction(ACTION_STREAM_MUTE_CHANGED);
            mContext.registerReceiver(mVolumeReceiver, filter, Context.RECEIVER_EXPORTED);
            Slog.i(TAG, "Registered VOLUME_CHANGED / STREAM_MUTE_CHANGED BroadcastReceiver");
        } catch (Throwable t) {
            Slog.w(TAG, "Failed to register volume BroadcastReceiver", t);
        }
    }

    public int getMusicVolumePercent() {
        if (mAudioManager == null) {
            return 100;
        }
        int max = Math.max(1, mAudioManager.getStreamMaxVolume(AudioManager.STREAM_MUSIC));
        int cur = mAudioManager.getStreamVolume(AudioManager.STREAM_MUSIC);
        return Math.max(0, Math.min(100, Math.round((cur * 100.0f) / max)));
    }

    public boolean isMusicMuted() {
        if (mAudioManager == null) {
            return false;
        }
        return mAudioManager.isStreamMute(AudioManager.STREAM_MUSIC);
    }

    public void applyHostVolume(int percent, boolean muted) {
        if (mAudioManager == null) {
            return;
        }
        mLastHostApplyMs = SystemClock.elapsedRealtime();
        int clamped = Math.max(0, Math.min(100, percent));
        int max = Math.max(1, mAudioManager.getStreamMaxVolume(AudioManager.STREAM_MUSIC));
        int targetIdx = Math.round((clamped * max) / 100.0f);
        mLastReportedPct = clamped;
        mLastReportedMuted = muted;
        try {
            boolean curMuted = mAudioManager.isStreamMute(AudioManager.STREAM_MUSIC);
            if (muted) {
                if (!curMuted) {
                    mAudioManager.adjustStreamVolume(AudioManager.STREAM_MUSIC, AudioManager.ADJUST_MUTE, 0);
                }
            } else {
                if (curMuted) {
                    mAudioManager.adjustStreamVolume(AudioManager.STREAM_MUSIC, AudioManager.ADJUST_UNMUTE, 0);
                }
                int curIdx = mAudioManager.getStreamVolume(AudioManager.STREAM_MUSIC);
                if (curIdx != targetIdx) {
                    mAudioManager.setStreamVolume(AudioManager.STREAM_MUSIC, targetIdx, 0);
                }
            }
            mLastHostApplyMs = SystemClock.elapsedRealtime();
            Slog.i(TAG, "Applied host volume percent=" + clamped + " idx=" + targetIdx + "/" + max + " muted=" + muted);
        } catch (Throwable t) {
            Slog.w(TAG, "applyHostVolume failed", t);
        }
    }

    private void notifyHostIfUserInitiated(String source) {
        if (SystemClock.elapsedRealtime() - mLastHostApplyMs < 450L) {
            return; // Ignore echo from host-initiated volume sync
        }
        int pct = getMusicVolumePercent();
        boolean muted = isMusicMuted();
        if (pct == mLastReportedPct && muted == mLastReportedMuted) {
            return; // Deduplicate IVolumeController + BroadcastReceiver firing together
        }
        mLastReportedPct = pct;
        mLastReportedMuted = muted;
        Listener l = mListener;
        if (l != null) {
            Slog.i(TAG, "Android volume changed (" + source + ") -> percent=" + pct + " muted=" + muted);
            l.onAndroidVolumeChanged(pct, muted);
        }
    }

    @Override
    public void displaySafeVolumeWarning(int flags) {}

    @Override
    public void volumeChanged(int streamType, int flags) {
        if (streamType != AudioManager.STREAM_MUSIC && streamType != AudioManager.USE_DEFAULT_STREAM_TYPE) {
            return;
        }
        notifyHostIfUserInitiated("volumeController");
    }

    @Override
    public void masterMuteChanged(int flags) {
        notifyHostIfUserInitiated("masterMute");
    }

    @Override
    public void setLayoutDirection(int layoutDirection) {}

    @Override
    public void dismiss() {}

    @Override
    public void setA11yMode(int mode) {}

    @Override
    public void displayCsdWarning(int warning, int displayDurationMs) {}
}
