package com.android.systemui.openwsa;

import android.app.Activity;
import android.os.Bundle;
import android.util.Slog;

/**
 * Zero-overhead transparent desktop HOME placeholder for OpenWSA (Android 15).
 * Replaces com.android.settings/.FallbackHome immediately after User 0 unlocks,
 * eliminating FallbackHome's 500ms polling loop while remaining completely invisible
 * (WsaTaskManager treats ACTIVITY_TYPE_HOME as non-windowed).
 */
public final class DesktopHomeActivity extends Activity {
    private static final String TAG = "OpenWsaDesktopHome";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Slog.i(TAG, "DesktopHomeActivity active (FallbackHome replaced, 0% idle CPU)");
    }

    @Override
    public void onBackPressed() {
        // No-op: never finish the root home activity
    }
}
