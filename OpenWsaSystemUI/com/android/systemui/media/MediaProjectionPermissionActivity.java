package com.android.systemui.media;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.media.projection.IMediaProjection;
import android.media.projection.IMediaProjectionManager;
import android.media.projection.MediaProjectionManager;
import android.os.Bundle;
import android.os.IBinder;
import android.os.ServiceManager;
import android.util.Slog;

/**
 * Clean, lightweight screen-capture consent dialog for Android 15 (API 35).
 */
public class MediaProjectionPermissionActivity extends Activity {
    private static final String TAG = "OpenWsaMediaProj";

    private String mPackageName;
    private int mUid;
    private IMediaProjectionManager mService;
    private boolean mHandled = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        mPackageName = getCallingPackage();
        IBinder b = ServiceManager.getService(MEDIA_PROJECTION_SERVICE);
        mService = IMediaProjectionManager.Stub.asInterface(b);
        if (mPackageName == null || mService == null) {
            finishWithCancel();
            return;
        }
        try {
            ApplicationInfo ai = getPackageManager().getApplicationInfo(mPackageName, 0);
            mUid = ai.uid;
            CharSequence appLabel = ai.loadLabel(getPackageManager());
            String name = (appLabel != null && appLabel.length() > 0) ? appLabel.toString() : mPackageName;

            if (mService.hasProjectionPermission(mUid, mPackageName)) {
                grantProjection();
                return;
            }

            new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                    .setTitle("开始录制或投射屏幕？")
                    .setMessage(name + " 请求捕获 OpenWSA 屏幕上显示的所有内容。")
                    .setPositiveButton("立即开始", (d, w) -> grantProjection())
                    .setNegativeButton("取消", (d, w) -> finishWithCancel())
                    .setOnCancelListener(d -> finishWithCancel())
                    .show();
        } catch (Throwable t) {
            Slog.e(TAG, "Failed to show MediaProjection dialog", t);
            finishWithCancel();
        }
    }

    private void grantProjection() {
        if (mHandled) return;
        mHandled = true;
        try {
            IMediaProjection projection = mService.createProjection(
                    mUid, mPackageName, MediaProjectionManager.TYPE_SCREEN_CAPTURE, false, getDisplayId());
            Intent data = new Intent();
            data.putExtra(MediaProjectionManager.EXTRA_MEDIA_PROJECTION, projection.asBinder());
            setResult(RESULT_OK, data);
        } catch (Throwable t) {
            Slog.e(TAG, "createProjection failed", t);
            setResult(RESULT_CANCELED);
        }
        finish();
    }

    private void finishWithCancel() {
        if (mHandled) return;
        mHandled = true;
        setResult(RESULT_CANCELED);
        finish();
    }
}
