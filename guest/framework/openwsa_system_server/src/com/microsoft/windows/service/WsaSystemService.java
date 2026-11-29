package com.microsoft.windows.service;

import android.content.BroadcastReceiver;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.provider.Settings;
import android.util.Slog;
import com.android.server.SystemService;
import com.android.server.wm.WsaLaunchParamsModifier;
import java.util.ArrayList;
import java.util.List;

/**
 * OpenWSA clean-room open-source SystemService registered via config_deviceSpecificSystemServices.
 */
public class WsaSystemService extends SystemService {
    private static final String TAG = "OpenWsaSystemService";
    private final Context mContext;
    private WsaLaunchParamsModifier mLaunchModifier;
    private WsaSystemServerService mService;

    public WsaSystemService(Context context) {
        super(context);
        mContext = context;
    }

    @Override
    public void onStart() {
        Slog.i(TAG, "Starting OpenWSA desktop windowing system service");
        mLaunchModifier = WsaLaunchParamsModifier.CreateWsaModifier(mContext);
        mService = new WsaSystemServerService(mContext, mLaunchModifier);
    }

    @Override
    public void onBootPhase(int phase) {
        if (phase == PHASE_THIRD_PARTY_APPS_CAN_START) {
            try {
                ContentResolver cr = mContext.getContentResolver();
                Settings.Global.putInt(cr, "force_resizable_activities", 1);
                Settings.Global.putInt(cr, "enable_non_resizable_multi_window", 1);
                Slog.i(TAG, "Enabled desktop universal resizeability (force_resizable_activities=1)");
            } catch (Throwable t) {
                Slog.w(TAG, "Failed to apply desktop resizeability globals: " + t);
            }
            applyDesktopCompatToAllInstalledPackages();
            registerPackageAddedReceiver();
        }
    }

    private void applyDesktopCompatToAllInstalledPackages() {
        try {
            PackageManager pm = mContext.getPackageManager();
            if (pm == null) return;
            List<PackageInfo> pkgs = pm.getInstalledPackages(0);
            if (pkgs == null) return;
            List<String> names = new ArrayList<>(pkgs.size());
            for (PackageInfo pi : pkgs) {
                if (pi == null || pi.packageName == null) continue;
                String p = pi.packageName;
                if ("android".equals(p) || "com.android.systemui".equals(p)) continue;
                names.add(p);
            }
            WsaLaunchParamsModifier.applyDesktopOrientationCompatBatch(names);
        } catch (Throwable t) {
            Slog.w(TAG, "applyDesktopCompatToAllInstalledPackages failed: " + t);
        }
    }

    private void registerPackageAddedReceiver() {
        try {
            IntentFilter filter = new IntentFilter(Intent.ACTION_PACKAGE_ADDED);
            filter.addDataScheme("package");
            mContext.registerReceiver(new BroadcastReceiver() {
                @Override
                public void onReceive(Context ctx, Intent intent) {
                    if (intent == null) return;
                    Uri data = intent.getData();
                    if (data == null) return;
                    String pkg = data.getSchemeSpecificPart();
                    if (pkg != null && !pkg.isEmpty() && !"com.android.systemui".equals(pkg) && !"android".equals(pkg)) {
                        WsaLaunchParamsModifier.applyDesktopOrientationCompatForce(pkg);
                    }
                }
            }, filter);
        } catch (Throwable t) {
            Slog.w(TAG, "registerPackageAddedReceiver failed: " + t);
        }
    }
}
