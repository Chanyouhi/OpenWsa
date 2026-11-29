package com.android.systemui.usb;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.debug.IAdbManager;
import android.os.Bundle;
import android.os.IBinder;
import android.os.ServiceManager;
import android.util.Slog;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Clean, lightweight USB/ADB RSA key confirmation dialog for OpenWSA.
 */
public class UsbDebuggingActivity extends Activity {
    private static final String TAG = "OpenWsaUsbDebug";
    private String mKey;
    private boolean mDecided = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Intent intent = getIntent();
        String fingerprints = intent != null ? intent.getStringExtra("fingerprints") : "";
        mKey = intent != null ? intent.getStringExtra("key") : null;
        if (mKey == null) {
            finish();
            return;
        }

        LinearLayout container = new LinearLayout(this);
        container.setOrientation(LinearLayout.VERTICAL);
        int pad = Math.round(20 * getResources().getDisplayMetrics().density);
        container.setPadding(pad, pad / 2, pad, 0);

        TextView msg = new TextView(this);
        msg.setText("计算机 RSA 密钥指纹：\n" + (fingerprints != null ? fingerprints : ""));
        container.addView(msg);

        CheckBox alwaysAllow = new CheckBox(this);
        alwaysAllow.setText("一律允许使用这台计算机进行调试");
        alwaysAllow.setChecked(true);
        container.addView(alwaysAllow);

        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("允许 USB 调试吗？")
                .setView(container)
                .setPositiveButton("允许", (d, w) -> respond(true, alwaysAllow.isChecked()))
                .setNegativeButton("取消", (d, w) -> respond(false, false))
                .setOnCancelListener(d -> respond(false, false))
                .show();
    }

    private void respond(boolean allow, boolean always) {
        if (mDecided) return;
        mDecided = true;
        try {
            IBinder b = ServiceManager.getService(Context.ADB_SERVICE);
            IAdbManager adb = IAdbManager.Stub.asInterface(b);
            if (adb != null) {
                if (allow) {
                    adb.allowDebugging(always, mKey);
                } else {
                    adb.denyDebugging();
                }
            }
        } catch (Throwable t) {
            Slog.e(TAG, "IAdbManager response failed", t);
        }
        finish();
    }
}
