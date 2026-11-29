package com.microsoft.windows.pdk.notifications;

import android.os.RemoteException;
import android.os.ServiceManager;
import android.util.Slog;
import com.microsoft.windows.service.notifications.IWsaNotifications;

/**
 * OpenWSA clean-room open-source notifications allowlist client.
 */
public class WsaNotifications {
    private static final String TAG = "OpenWsaNotifications";
    private final IWsaNotifications mService;

    private WsaNotifications() {
        mService = IWsaNotifications.Stub.asInterface(
                ServiceManager.waitForService(IWsaNotifications.class.getName()));
        if (mService == null) {
            Slog.wtf(TAG, "Failed to find IWsaNotifications service");
            throw new IllegalStateException("Failed to find IWsaNotifications service");
        }
    }

    public static WsaNotifications getInstance() {
        return new WsaNotifications();
    }

    public void addPowerSaveTempAllowlistApp(
            String name, long duration, int userId, int reasonCode, String reason) throws RemoteException {
        mService.addPowerSaveTempAllowlistApp(name, duration, userId, reasonCode, reason);
    }

    public int[] getAppIdTempAllowlist() throws RemoteException {
        return mService.getAppIdTempAllowlist();
    }

    public int getAppStandbyBucket(String packageName, String callingPackage, int userId) throws RemoteException {
        return mService.getAppStandbyBucket(packageName, callingPackage, userId);
    }
}
