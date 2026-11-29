package com.android.systemui.openwsa;

import android.app.AlarmManager;
import android.app.UiModeManager;
import android.content.BroadcastReceiver;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.Drawable;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.os.UserManager;
import android.provider.Settings;
import android.util.Slog;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/**
 * Unified clean-room open-source host integration channels for OpenWSA (zero librcm.so):
 *   - Intents      : Launch Android apps/URIs from Windows
 *   - Settings     : Sync DevMode/ADB, Dark Mode, TimeZone, Network state
 *   - Apps         : Sync launchable Android apps & PNG icons to Windows Start Menu
 *   - Clipboard    : Bidirectional text sync via /mnt/shared_mem/
 *   - Notification : Forward Android toasts & notifications to Windows Toasts
 *
 * Replaces Microsoft SystemApp.apk, UserApp.apk, and NotificationRedirectionHandler.
 */
public final class OpenWsaCoreChannels {
    private static final String TAG = "OpenWsaCore";

    private final Context mContext;
    private final Handler mMainHandler = new Handler(Looper.getMainLooper());
    private final OpenWsaVsockChannel mIntentsCh;
    private final OpenWsaVsockChannel mSettingsCh;
    private final OpenWsaVsockChannel mAppsCh;
    private final OpenWsaVsockChannel mClipCh;
    private final OpenWsaVsockChannel mNotifCh;
    private final OpenWsaInputHandler mInputHandler;

    private volatile String mLastClipFromHost = "";
    private volatile ClipboardManager mClipboard;
    private final List<String> mPendingLaunches = new ArrayList<>();
    private final Object mLaunchLock = new Object();

    public OpenWsaCoreChannels(Context context) {
        mContext = context;
        mSettingsCh = new OpenWsaVsockChannel("Settings", new OpenWsaVsockChannel.MessageListener() {
            @Override
            public void onMessage(OpenWsaVsockChannel ch, OpenWsaProto.ApiMsg msg) {
                handleSettings(ch, msg);
            }
        });
        mIntentsCh = new OpenWsaVsockChannel("Intents", new OpenWsaVsockChannel.MessageListener() {
            @Override
            public void onMessage(OpenWsaVsockChannel ch, OpenWsaProto.ApiMsg msg) {
                handleIntents(ch, msg);
            }
        });
        mAppsCh = new OpenWsaVsockChannel("Apps", new OpenWsaVsockChannel.MessageListener() {
            @Override
            public void onMessage(OpenWsaVsockChannel ch, OpenWsaProto.ApiMsg msg) {
                handleApps(ch, msg);
            }
        });
        mClipCh = new OpenWsaVsockChannel("Clipboard", new OpenWsaVsockChannel.MessageListener() {
            @Override
            public void onConnected(OpenWsaVsockChannel ch) {
                byte[] shm = new OpenWsaProto.Writer()
                        .tagString(1, "server_clipboard")
                        .tagVarint(2, 65536)
                        .toByteArray();
                byte[] req = new OpenWsaProto.Writer().tagBytes(1, shm).toByteArray();
                byte[] msg = new OpenWsaProto.Writer().tagVarint(1, 3 /* RequestSharedMemory */).tagBytes(4, req).toByteArray();
                ch.sendCall(msg);
            }

            @Override
            public void onMessage(OpenWsaVsockChannel ch, OpenWsaProto.ApiMsg msg) {
                handleClipboard(ch, msg);
            }
        });
        mNotifCh = new OpenWsaVsockChannel("Notification", new OpenWsaVsockChannel.MessageListener() {
            @Override
            public void onMessage(OpenWsaVsockChannel ch, OpenWsaProto.ApiMsg msg) {
                // Replies from host notification channel are fire-and-forget
            }
        });
        mInputHandler = new OpenWsaInputHandler(context);
    }

    public void startAll() {
        mSettingsCh.start();
        mIntentsCh.start();
        mAppsCh.start();
        mClipCh.start();
        mNotifCh.start();
        mInputHandler.start();
        setupClipboardListener();
        setupPackageReceiver();
        setupUserUnlockedReceiver();
        setupDefaultIme();
        Slog.i(TAG, "Started all OpenWSA core AF_VSOCK channels (Settings, Intents, Apps, Clipboard, Notification, UserInput)");
    }

    private void setupDefaultIme() {
        try {
            String imeId = "com.android.systemui/.openwsa.OpenWsaImeService";
            String curEnabled = Settings.Secure.getString(
                    mContext.getContentResolver(), Settings.Secure.ENABLED_INPUT_METHODS);
            StringBuilder sb = new StringBuilder();
            boolean hasOpenWsaIme = false;
            if (curEnabled != null && !curEnabled.isEmpty()) {
                for (String part : curEnabled.split(":")) {
                    if (part.isEmpty()
                            || part.contains("com.microsoft.windows")
                            || part.contains("com.android.inputmethod.latin")) {
                        continue;
                    }
                    if (part.equals(imeId) || part.startsWith(imeId + ";")) {
                        hasOpenWsaIme = true;
                    }
                    if (sb.length() > 0) sb.append(':');
                    sb.append(part);
                }
            }
            if (!hasOpenWsaIme) {
                if (sb.length() > 0) sb.append(':');
                sb.append(imeId);
            }
            String newEnabled = sb.toString();
            if (!newEnabled.equals(curEnabled)) {
                Settings.Secure.putString(
                        mContext.getContentResolver(), Settings.Secure.ENABLED_INPUT_METHODS, newEnabled);
                Slog.i(TAG, "Updated enabled IMEs: " + newEnabled);
            }

            String curDef = Settings.Secure.getString(
                    mContext.getContentResolver(), Settings.Secure.DEFAULT_INPUT_METHOD);
            boolean curDefMissing = false;
            if (curDef != null && !curDef.isEmpty()) {
                int slash = curDef.indexOf('/');
                if (slash > 0) {
                    String defPkg = curDef.substring(0, slash);
                    try {
                        mContext.getPackageManager().getPackageInfo(defPkg, 0);
                    } catch (Throwable notFound) {
                        curDefMissing = true;
                    }
                }
            }
            if (curDef == null || curDef.isEmpty()
                    || curDef.contains("com.microsoft.windows")
                    || curDef.contains("com.android.inputmethod.latin")
                    || curDefMissing) {
                Settings.Secure.putString(
                        mContext.getContentResolver(), Settings.Secure.DEFAULT_INPUT_METHOD, imeId);
                Slog.i(TAG, "Configured default desktop IME: " + imeId + " (was=" + curDef + ")");
            } else {
                Slog.i(TAG, "Preserved user-selected IME: " + curDef);
            }
        } catch (Throwable t) {
            Slog.w(TAG, "Failed to configure default IME", t);
        }
    }

    private void setupUserUnlockedReceiver() {
        try {
            IntentFilter f = new IntentFilter(Intent.ACTION_USER_UNLOCKED);
            mContext.registerReceiver(new BroadcastReceiver() {
                @Override
                public void onReceive(Context ctx, Intent intent) {
                    Slog.i(TAG, "ACTION_USER_UNLOCKED received -> enforcing default IME & flushing pending launches");
                    setupDefaultIme();
                    flushPendingLaunches();
                }
            }, f);
        } catch (Throwable t) {
            Slog.w(TAG, "setupUserUnlockedReceiver err", t);
        }
    }

    private boolean isUserUnlockedSafe() {
        try {
            UserManager um = (UserManager) mContext.getSystemService(Context.USER_SERVICE);
            return um == null || um.isUserUnlocked();
        } catch (Throwable t) {
            return true;
        }
    }

    private void flushPendingLaunches() {
        List<String> todo;
        synchronized (mLaunchLock) {
            if (mPendingLaunches.isEmpty()) return;
            todo = new ArrayList<>(mPendingLaunches);
            mPendingLaunches.clear();
        }
        for (String target : todo) {
            Slog.i(TAG, "Flushing deferred cold-boot launch: " + target);
            if (!launchTargetNow(target)) {
                scheduleRetryLaunch(target, 15);
            }
        }
    }

    private void scheduleRetryLaunch(final String target, final int retriesLeft) {
        if (retriesLeft <= 0) {
            Slog.w(TAG, "Gave up deferred launch after retries: " + target);
            return;
        }
        mMainHandler.postDelayed(() -> {
            synchronized (mLaunchLock) {
                if (!mPendingLaunches.contains(target)) return;
            }
            if (launchTargetNow(target)) {
                Slog.i(TAG, "Deferred launch succeeded on retry: " + target);
            } else {
                scheduleRetryLaunch(target, retriesLeft - 1);
            }
        }, 600);
    }

    // -------------------------------------------------------------------------
    // 1. Intents Channel (LaunchUri / LaunchPackage)
    // -------------------------------------------------------------------------
    private void handleIntents(OpenWsaVsockChannel ch, OpenWsaProto.ApiMsg msg) {
        if (msg.isReply || msg.payload == null) return;
        List<OpenWsaProto.Field> fields = OpenWsaProto.parse(msg.payload);
        int msgType = (int) OpenWsaProto.getVarint(fields, 1, 0);
        byte[] actId = OpenWsaProto.getBytes(fields, 2);
        boolean ok = false;

        try {
            if (msgType == 1) { // LaunchUri { 1: uri }
                byte[] sub = OpenWsaProto.getBytes(fields, 4);
                String uri = sub != null ? OpenWsaProto.getString(OpenWsaProto.parse(sub), 1, "") : "";
                ok = launchTarget(uri);
            } else if (msgType == 2) { // LaunchPackage { 1: pkg }
                byte[] sub = OpenWsaProto.getBytes(fields, 5);
                String pkg = sub != null ? OpenWsaProto.getString(OpenWsaProto.parse(sub), 1, "") : "";
                ok = launchTarget(pkg);
            }
        } catch (Throwable t) {
            Slog.w(TAG, "handleIntents error type=" + msgType, t);
        }

        OpenWsaProto.Writer rep = new OpenWsaProto.Writer().tagVarint(1, msgType);
        if (actId != null) rep.tagBytes(2, actId);
        rep.tagBytes(3, new OpenWsaProto.Writer().tagVarint(1, ok ? 1 : 0).toByteArray());
        ch.sendReply(msg.callId, ok ? 0 : -1, rep.toByteArray());
    }

    private boolean launchTarget(String target) {
        if (target == null || target.isEmpty()) return false;
        if (launchTargetNow(target)) return true;

        // During cold boot (before CE storage / ACTION_USER_UNLOCKED), third-party apps like
        // com.android.chrome are invisible to getLaunchIntentForPackage(). Defer and retry cleanly!
        boolean unlocked = isUserUnlockedSafe();
        Slog.i(TAG, "Target '" + target + "' not ready yet (userUnlocked=" + unlocked + ") -> deferring launch");
        synchronized (mLaunchLock) {
            if (!mPendingLaunches.contains(target)) {
                mPendingLaunches.add(target);
            }
        }
        scheduleRetryLaunch(target, unlocked ? 12 : 60);
        return true;
    }

    private boolean launchTargetNow(String rawTarget) {
        if (rawTarget == null || rawTarget.isEmpty()) return false;
        String target = rawTarget.trim();
        if (target.startsWith("wsa://")) {
            target = target.substring("wsa://".length());
            int slash = target.indexOf('/');
            if (slash > 0) target = target.substring(0, slash);
        }
        Slog.i(TAG, "Launching target: " + target);
        try {
            PackageManager pm = mContext.getPackageManager();
            Intent intent = null;
            if (target.startsWith("android-app://")) {
                String pkg = target.substring("android-app://".length());
                int slash = pkg.indexOf('/');
                if (slash > 0) pkg = pkg.substring(0, slash);
                intent = pm.getLaunchIntentForPackage(pkg);
                if (intent == null) {
                    intent = Intent.parseUri(target, Intent.URI_ANDROID_APP_SCHEME);
                }
            } else if (target.contains("://")) {
                intent = new Intent(Intent.ACTION_VIEW, Uri.parse(target));
            } else {
                intent = pm.getLaunchIntentForPackage(target);
                if (intent == null) {
                    // Fallback: query explicit MAIN/LAUNCHER activity for package
                    Intent q = new Intent(Intent.ACTION_MAIN);
                    q.addCategory(Intent.CATEGORY_LAUNCHER);
                    q.setPackage(target);
                    List<ResolveInfo> ris = pm.queryIntentActivities(q, 0);
                    if (ris != null && !ris.isEmpty() && ris.get(0).activityInfo != null) {
                        intent = new Intent(Intent.ACTION_MAIN);
                        intent.addCategory(Intent.CATEGORY_LAUNCHER);
                        intent.setClassName(target, ris.get(0).activityInfo.name);
                    }
                }
            }
            if (intent == null) {
                Slog.w(TAG, "No launch intent found yet for: " + target);
                return false;
            }
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
            mContext.startActivity(intent);
            synchronized (mLaunchLock) {
                mPendingLaunches.remove(rawTarget);
                mPendingLaunches.remove(target);
            }
            return true;
        } catch (Throwable t) {
            Slog.w(TAG, "launchTargetNow failed for " + target + ": " + t.getMessage());
            return false;
        }
    }

    // -------------------------------------------------------------------------
    // 2. Settings Channel (SyncAll / DevMode / DarkMode / TimeZone / Network)
    // -------------------------------------------------------------------------
    private void handleSettings(OpenWsaVsockChannel ch, OpenWsaProto.ApiMsg msg) {
        if (msg.isReply || msg.payload == null) return;
        List<OpenWsaProto.Field> fields = OpenWsaProto.parse(msg.payload);
        int msgType = (int) OpenWsaProto.getVarint(fields, 1, 0);
        byte[] actId = OpenWsaProto.getBytes(fields, 2);

        try {
            // Field 5: DateTime { 3: timezone }
            byte[] dt = OpenWsaProto.getBytes(fields, 5);
            if (dt != null) {
                String tz = OpenWsaProto.getString(OpenWsaProto.parse(dt), 3, "");
                if (!tz.isEmpty()) {
                    try {
                        AlarmManager am = (AlarmManager) mContext.getSystemService(Context.ALARM_SERVICE);
                        if (am != null) am.setTimeZone(tz);
                    } catch (Throwable ignored) {}
                }
            }
            // Field 6: DarkMode { 1: enabled }
            byte[] dm = OpenWsaProto.getBytes(fields, 6);
            if (dm != null) {
                boolean dark = OpenWsaProto.getVarint(OpenWsaProto.parse(dm), 1, 0) != 0;
                try {
                    UiModeManager umm = (UiModeManager) mContext.getSystemService(Context.UI_MODE_SERVICE);
                    if (umm != null) {
                        umm.setNightMode(dark ? UiModeManager.MODE_NIGHT_YES : UiModeManager.MODE_NIGHT_NO);
                    }
                } catch (Throwable ignored) {}
            }
            // Field 13: DeveloperMode { 1: enabled }
            byte[] dev = OpenWsaProto.getBytes(fields, 13);
            if (dev != null) {
                int on = (OpenWsaProto.getVarint(OpenWsaProto.parse(dev), 1, 0) != 0) ? 1 : 0;
                try {
                    Settings.Global.putInt(mContext.getContentResolver(), Settings.Global.DEVELOPMENT_SETTINGS_ENABLED, on);
                    Settings.Global.putInt(mContext.getContentResolver(), Settings.Global.ADB_ENABLED, on);
                } catch (Throwable t) {
                    Slog.w(TAG, "Failed to update ADB/DevMode=" + on, t);
                }
            }
        } catch (Throwable t) {
            Slog.w(TAG, "handleSettings err type=" + msgType, t);
        }

        OpenWsaProto.Writer rep = new OpenWsaProto.Writer().tagVarint(1, msgType);
        if (actId != null) rep.tagBytes(2, actId);
        ch.sendReply(msg.callId, 0, rep.toByteArray());
    }

    // -------------------------------------------------------------------------
    // 3. Apps Channel (SyncCompatShims / GetList / Package Status)
    // -------------------------------------------------------------------------
    private void handleApps(OpenWsaVsockChannel ch, OpenWsaProto.ApiMsg msg) {
        if (msg.isReply || msg.payload == null) return;
        List<OpenWsaProto.Field> fields = OpenWsaProto.parse(msg.payload);
        int msgType = (int) OpenWsaProto.getVarint(fields, 1, 0);
        byte[] actId = OpenWsaProto.getBytes(fields, 2);

        if (msgType == 1) { // GetList -> reply with repeated App in field 3
            byte[] listBody = buildInstalledAppsList();
            OpenWsaProto.Writer rep = new OpenWsaProto.Writer().tagVarint(1, 1);
            if (actId != null) rep.tagBytes(2, actId);
            rep.tagBytes(3, listBody);
            ch.sendReply(msg.callId, 0, rep.toByteArray());
            Slog.i(TAG, "Apps: replied GetList (" + listBody.length + " bytes)");
        } else {
            OpenWsaProto.Writer rep = new OpenWsaProto.Writer().tagVarint(1, msgType);
            if (actId != null) rep.tagBytes(2, actId);
            rep.tagBytes(5, new OpenWsaProto.Writer().tagVarint(1, 1).toByteArray());
            ch.sendReply(msg.callId, 0, rep.toByteArray());
        }
    }

    private byte[] buildInstalledAppsList() {
        OpenWsaProto.Writer listW = new OpenWsaProto.Writer();
        try {
            PackageManager pm = mContext.getPackageManager();
            Intent q = new Intent(Intent.ACTION_MAIN);
            q.addCategory(Intent.CATEGORY_LAUNCHER);
            // Include direct-boot-unaware apps so cold-boot GetList never wipes user app shortcuts!
            int flags = PackageManager.MATCH_DIRECT_BOOT_AWARE | PackageManager.MATCH_DIRECT_BOOT_UNAWARE;
            List<ResolveInfo> ris = pm.queryIntentActivities(q, flags);
            Set<String> seen = new HashSet<>();
            for (ResolveInfo ri : ris) {
                if (ri == null || ri.activityInfo == null) continue;
                String pkg = ri.activityInfo.packageName;
                if (pkg == null || seen.contains(pkg)) continue;
                seen.add(pkg);
                byte[] appMsg = encodeApp(pm, pkg, ri);
                if (appMsg != null) listW.tagBytes(1, appMsg);
            }
        } catch (Throwable t) {
            Slog.w(TAG, "buildInstalledAppsList err", t);
        }
        return listW.toByteArray();
    }

    private byte[] encodeApp(PackageManager pm, String pkg, ResolveInfo ri) {
        try {
            ApplicationInfo ai = pm.getApplicationInfo(pkg, 0);
            CharSequence labelCs = (ri != null) ? ri.loadLabel(pm) : pm.getApplicationLabel(ai);
            String label = (labelCs != null && labelCs.length() > 0) ? labelCs.toString() : pkg;
            String ver = "1.0";
            try {
                PackageInfo pi = pm.getPackageInfo(pkg, 0);
                if (pi != null && pi.versionName != null) ver = pi.versionName;
            } catch (Throwable ignored) {}
            boolean uninstallable = (ai.flags & ApplicationInfo.FLAG_SYSTEM) == 0;

            OpenWsaProto.Writer appW = new OpenWsaProto.Writer()
                    .tagString(1, pkg)
                    .tagString(2, label)
                    .tagString(3, ver);

            byte[] png = renderIconPng(pm, ai);
            if (png != null && png.length > 0) {
                byte[] pngProto = new OpenWsaProto.Writer()
                        .tagVarint(1, 64)
                        .tagVarint(2, 64)
                        .tagBytes(4, png)
                        .tagVarint(5, png.length)
                        .toByteArray();
                appW.tagBytes(5, pngProto);
            }
            appW.tagVarint(6, 1); // is_launchable
            appW.tagVarint(7, uninstallable ? 1 : 0);
            return appW.toByteArray();
        } catch (Throwable t) {
            return null;
        }
    }

    private static byte[] renderIconPng(PackageManager pm, ApplicationInfo ai) {
        try {
            Drawable d = pm.getApplicationIcon(ai);
            if (d == null) return null;
            Bitmap bmp = Bitmap.createBitmap(64, 64, Bitmap.Config.ARGB_8888);
            Canvas c = new Canvas(bmp);
            d.setBounds(0, 0, 64, 64);
            d.draw(c);
            ByteArrayOutputStream bos = new ByteArrayOutputStream(2048);
            bmp.compress(Bitmap.CompressFormat.PNG, 90, bos);
            bmp.recycle();
            return bos.toByteArray();
        } catch (Throwable t) {
            return null;
        }
    }

    private void setupPackageReceiver() {
        try {
            IntentFilter f = new IntentFilter();
            f.addAction(Intent.ACTION_PACKAGE_ADDED);
            f.addAction(Intent.ACTION_PACKAGE_REMOVED);
            f.addDataScheme("package");
            mContext.registerReceiver(new BroadcastReceiver() {
                @Override
                public void onReceive(Context ctx, Intent intent) {
                    if (intent == null || intent.getData() == null) return;
                    String pkg = intent.getData().getSchemeSpecificPart();
                    if (pkg == null || pkg.isEmpty()) return;
                    int action = Intent.ACTION_PACKAGE_REMOVED.equals(intent.getAction()) ? 2 : 1;
                    byte[] appMsg = (action == 1)
                            ? encodeApp(ctx.getPackageManager(), pkg, null)
                            : new OpenWsaProto.Writer().tagString(1, pkg).toByteArray();
                    if (appMsg != null && mAppsCh.isConnected()) {
                        byte[] status = new OpenWsaProto.Writer().tagBytes(1, appMsg).tagVarint(2, action).toByteArray();
                        byte[] msg = new OpenWsaProto.Writer().tagVarint(1, 2).tagBytes(4, status).toByteArray();
                        mAppsCh.sendCall(msg);
                    }
                }
            }, f);
        } catch (Throwable t) {
            Slog.w(TAG, "setupPackageReceiver err", t);
        }
    }

    // -------------------------------------------------------------------------
    // 4. Clipboard Channel (Bidirectional Win <-> Android via /mnt/shared_mem/)
    // -------------------------------------------------------------------------
    private void setupClipboardListener() {
        mMainHandler.post(() -> {
            try {
                mClipboard = (ClipboardManager) mContext.getSystemService(Context.CLIPBOARD_SERVICE);
                if (mClipboard != null) {
                    mClipboard.addPrimaryClipChangedListener(this::onAndroidClipboardChanged);
                }
            } catch (Throwable t) {
                Slog.w(TAG, "ClipboardManager init err", t);
            }
        });
    }

    private void handleClipboard(OpenWsaVsockChannel ch, OpenWsaProto.ApiMsg msg) {
        if (msg.isReply || msg.payload == null) return;
        List<OpenWsaProto.Field> fields = OpenWsaProto.parse(msg.payload);
        int msgType = (int) OpenWsaProto.getVarint(fields, 1, 0);
        byte[] actId = OpenWsaProto.getBytes(fields, 2);

        if (msgType == 1) { // SetServerClipboardContent { 5: { 1: SharedMemory, 2: ClipboardData } }
            try {
                byte[] sc = OpenWsaProto.getBytes(fields, 5);
                if (sc != null) {
                    List<OpenWsaProto.Field> scf = OpenWsaProto.parse(sc);
                    byte[] shmB = OpenWsaProto.getBytes(scf, 1);
                    byte[] dataB = OpenWsaProto.getBytes(scf, 2);
                    String secName = shmB != null ? OpenWsaProto.getString(OpenWsaProto.parse(shmB), 1, "") : "";
                    int size = 0, offset = 0;
                    if (dataB != null) {
                        byte[] itemB = OpenWsaProto.getBytes(OpenWsaProto.parse(dataB), 1);
                        if (itemB != null) {
                            List<OpenWsaProto.Field> itf = OpenWsaProto.parse(itemB);
                            size = (int) OpenWsaProto.getVarint(itf, 1, 0);
                            offset = (int) OpenWsaProto.getVarint(itf, 2, 0);
                        }
                    }
                    if (!secName.isEmpty() && size > 0 && size <= 1024 * 1024) {
                        File f = new File("/mnt/shared_mem/" + secName);
                        if (f.exists()) {
                            byte[] raw = new byte[size];
                            try (FileInputStream fis = new FileInputStream(f)) {
                                if (offset > 0) fis.skip(offset);
                                int n = fis.read(raw);
                                if (n > 0) {
                                    String text = new String(raw, 0, n, StandardCharsets.UTF_8);
                                    mLastClipFromHost = text;
                                    mMainHandler.post(() -> {
                                        if (mClipboard != null) {
                                            mClipboard.setPrimaryClip(ClipData.newPlainText("OpenWSA", text));
                                        }
                                    });
                                }
                            }
                        }
                    }
                }
            } catch (Throwable t) {
                Slog.w(TAG, "Clipboard Win->Android err", t);
            }
        }

        OpenWsaProto.Writer rep = new OpenWsaProto.Writer().tagVarint(1, msgType);
        if (actId != null) rep.tagBytes(2, actId);
        ch.sendReply(msg.callId, 0, rep.toByteArray());
    }

    private void onAndroidClipboardChanged() {
        try {
            if (mClipboard == null || !mClipCh.isConnected()) return;
            ClipData cd = mClipboard.getPrimaryClip();
            if (cd == null || cd.getItemCount() == 0) return;
            CharSequence cs = cd.getItemAt(0).coerceToText(mContext);
            if (cs == null) return;
            String text = cs.toString();
            if (text.isEmpty() || text.equals(mLastClipFromHost)) return;
            byte[] utf8 = text.getBytes(StandardCharsets.UTF_8);
            if (utf8.length > 512 * 1024) return;
            String secName = "server_clipboard";
            File f = new File("/mnt/shared_mem/" + secName);
            if (!f.exists()) return;
            try (FileOutputStream fos = new FileOutputStream(f)) {
                fos.write(utf8);
                fos.write(0);
            }
            byte[] shm = new OpenWsaProto.Writer().tagString(1, secName).tagVarint(2, utf8.length + 1).toByteArray();
            byte[] item = new OpenWsaProto.Writer().tagVarint(1, utf8.length).tagVarint(2, 0).tagVarint(3, 1).toByteArray();
            byte[] data = new OpenWsaProto.Writer().tagBytes(1, item).toByteArray();
            byte[] setC = new OpenWsaProto.Writer().tagBytes(1, shm).tagBytes(2, data).toByteArray();
            byte[] msg = new OpenWsaProto.Writer().tagVarint(1, 2 /* SetClientClipboardContent */).tagBytes(5, setC).toByteArray();
            mClipCh.sendCall(msg);
        } catch (Throwable ignored) {}
    }

    // -------------------------------------------------------------------------
    // 5. Notification Channel (Toasts & Notifications -> Windows Toasts)
    // -------------------------------------------------------------------------
    public void sendNotificationForToast(String pkg, String text, int durationMs, int id, String tag) {
        if (!mNotifCh.isConnected()) return;
        String appName = pkg;
        try {
            PackageManager pm = mContext.getPackageManager();
            CharSequence cs = pm.getApplicationLabel(pm.getApplicationInfo(pkg, 0));
            if (cs != null && cs.length() > 0) appName = cs.toString();
        } catch (Throwable ignored) {}
        byte[] detail = new OpenWsaProto.Writer()
                .tagString(1, appName)
                .tagString(2, appName)
                .tagString(3, text != null ? text : "")
                .toByteArray();
        byte[] msg = new OpenWsaProto.Writer()
                .tagVarint(1, 4 /* Toast */)
                .tagString(3, pkg != null ? pkg : "")
                .tagVarint(4, id)
                .tagBytes(6, detail)
                .tagString(11, tag != null ? tag : "")
                .toByteArray();
        mNotifCh.sendCall(msg);
    }

    public void sendNotificationRemoved(int id, String pkg, String tag) {
        if (!mNotifCh.isConnected()) return;
        byte[] msg = new OpenWsaProto.Writer()
                .tagVarint(1, 1 /* CancelNotification */)
                .tagString(3, pkg != null ? pkg : "")
                .tagVarint(4, id)
                .tagString(11, tag != null ? tag : "")
                .toByteArray();
        mNotifCh.sendCall(msg);
    }
}
