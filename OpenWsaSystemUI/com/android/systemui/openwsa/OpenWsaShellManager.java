package com.android.systemui.openwsa;

import android.app.ActivityManager;
import android.app.ActivityTaskManager;
import android.app.IActivityTaskManager;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.graphics.Rect;
import android.hardware.display.DisplayManager;
import android.os.IBinder;
import android.os.ServiceManager;
import android.util.Slog;
import android.view.Display;
import android.view.SurfaceControl;
import android.window.WindowContainerToken;
import android.window.WindowContainerTransaction;

import com.android.wm.shell.ShellTaskOrganizer;

import java.lang.reflect.Method;
import java.util.List;
import java.util.concurrent.ConcurrentHashMap;

/**
 * Clean-room open-source desktop Task & Window Manager for OpenWSA (zero librcm.so).
 * Replaces Microsoft's closed-source WsaTaskManager + ShellRedirectionHandler.
 *
 * Connects directly over AF_VSOCK "Shell" to RcmServer to synchronize Android tasks
 * with native Win32 desktop windows (create, update bounds, focus, minimize, close).
 */
public final class OpenWsaShellManager implements ShellTaskOrganizer.TaskListener {
    private static final String TAG = "OpenWsaShell";
    private static final int WINDOWING_MODE_FULLSCREEN = 1;
    private static final int WINDOWING_MODE_FREEFORM = 5;
    private static final long PRIMARY_WSA_DISPLAY_ID = 100L;

    private final Context mContext;
    private final DisplayManager mDisplayManager;
    private final ShellTaskOrganizer mOrganizer;
    private final OpenWsaVsockChannel mChannel;
    private final ConcurrentHashMap<Integer, ActivityManager.RunningTaskInfo> mTasks = new ConcurrentHashMap<>();
    private final ConcurrentHashMap<Integer, SurfaceControl> mLeashes = new ConcurrentHashMap<>();
    private final ConcurrentHashMap<Integer, Boolean> mImePolicyDisplays = new ConcurrentHashMap<>();

    public OpenWsaShellManager(Context context, ShellTaskOrganizer organizer) {
        mContext = context;
        mDisplayManager = (DisplayManager) context.getSystemService(Context.DISPLAY_SERVICE);
        mOrganizer = organizer;
        mChannel = new OpenWsaVsockChannel("Shell", new OpenWsaVsockChannel.MessageListener() {
            @Override
            public void onConnected(OpenWsaVsockChannel ch) {
                for (ActivityManager.RunningTaskInfo ti : mTasks.values()) {
                    sendWindowEvent(1 /* CreateTopLevelWindow */, 2, ti);
                }
            }

            @Override
            public void onMessage(OpenWsaVsockChannel ch, OpenWsaProto.ApiMsg msg) {
                handleHostShellMessage(ch, msg);
            }
        });
        mChannel.start();
    }

    private static boolean isIgnoredTask(ActivityManager.RunningTaskInfo ti) {
        if (ti == null || ti.taskId <= 2) return true;
        if (ti.baseActivity == null) return true;
        String pkg = ti.baseActivity.getPackageName();
        String cls = ti.baseActivity.getClassName();
        if (pkg == null || pkg.isEmpty()) return true;
        if ("com.android.systemui".equals(pkg) && cls != null && cls.contains("DesktopHomeActivity")) {
            return true;
        }
        return false;
    }

    private String resolveLabel(ActivityManager.RunningTaskInfo ti) {
        if (ti.taskDescription != null && ti.taskDescription.getLabel() != null
                && !ti.taskDescription.getLabel().isEmpty()) {
            return ti.taskDescription.getLabel();
        }
        if (ti.baseActivity != null) {
            try {
                PackageManager pm = mContext.getPackageManager();
                ApplicationInfo ai = pm.getApplicationInfo(ti.baseActivity.getPackageName(), 0);
                CharSequence cs = pm.getApplicationLabel(ai);
                if (cs != null && cs.length() > 0) return cs.toString();
            } catch (Throwable ignored) {}
            return ti.baseActivity.getPackageName();
        }
        return "Android App";
    }

    private long resolvePhysicalDisplayId(int androidDisplayId) {
        if (mDisplayManager != null) {
            try {
                Display d = mDisplayManager.getDisplay(androidDisplayId);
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
        }
        return (androidDisplayId == 0) ? PRIMARY_WSA_DISPLAY_ID : (PRIMARY_WSA_DISPLAY_ID + androidDisplayId);
    }

    private int resolveAndroidDisplayIdFromPhysical(long wsaDispId) {
        if (wsaDispId == 0L || wsaDispId == PRIMARY_WSA_DISPLAY_ID) return 0;
        if (mDisplayManager != null) {
            try {
                Display[] displays = mDisplayManager.getDisplays();
                if (displays != null) {
                    Method getAddr = Display.class.getMethod("getAddress");
                    for (Display d : displays) {
                        if (d == null) continue;
                        Object addr = getAddr.invoke(d);
                        if (addr != null) {
                            Method getPhys = addr.getClass().getMethod("getPhysicalDisplayId");
                            Object res = getPhys.invoke(addr);
                            if (res instanceof Long && ((Long) res) == wsaDispId) {
                                return d.getDisplayId();
                            }
                        }
                    }
                }
            } catch (Throwable ignored) {}
        }
        return 0;
    }

    private void sendWindowEvent(int msgType, int wrapperFn, ActivityManager.RunningTaskInfo ti) {
        if (isIgnoredTask(ti) || !mChannel.isConnected()) return;
        String pkg = (ti.baseActivity != null) ? ti.baseActivity.getPackageName() : "";
        String label = resolveLabel(ti);
        Rect b = new Rect(0, 0, 1280, 720);
        try {
            if (ti.configuration != null && ti.configuration.windowConfiguration != null) {
                Rect wb = ti.configuration.windowConfiguration.getBounds();
                if (wb != null && !wb.isEmpty()) b.set(wb);
            }
        } catch (Throwable ignored) {}

        long wsaDispId = resolvePhysicalDisplayId(ti.displayId);

        byte[] bounds = new OpenWsaProto.Writer()
                .tagVarint(1, Math.max(0, b.left))
                .tagVarint(2, Math.max(0, b.top))
                .tagVarint(3, Math.max(1, b.right))
                .tagVarint(4, Math.max(1, b.bottom))
                .toByteArray();

        byte[] winInfo = new OpenWsaProto.Writer()
                .tagVarint(1, ti.taskId)
                .tagString(2, pkg)
                .tagBytes(3, bounds)
                .tagVarint(4, wsaDispId)
                .tagString(5, label)
                .tagVarint(7, ti.isVisible ? 1 : 0)
                .toByteArray();

        byte[] wrapper = new OpenWsaProto.Writer()
                .tagBytes(1, winInfo)
                .toByteArray();

        byte[] payload = new OpenWsaProto.Writer()
                .tagVarint(1, msgType)
                .tagBytes(wrapperFn, wrapper)
                .toByteArray();

        mChannel.sendCall(payload);
    }

    private void ensureLocalImePolicy(int displayId) {
        if (displayId <= 0) return;
        if (Boolean.TRUE.equals(mImePolicyDisplays.get(displayId))) return;
        try {
            Class<?> wmgCls = Class.forName("android.view.WindowManagerGlobal");
            Object iwm = wmgCls.getMethod("getWindowManagerService").invoke(null);
            if (iwm != null) {
                // DISPLAY_IME_POLICY_LOCAL = 0: moves OpenWsaImeService onto this virtual display
                // so Android 15 RemoteInputConnection.requestCursorUpdates() is same-display and succeeds!
                iwm.getClass().getMethod("setDisplayImePolicy", int.class, int.class)
                        .invoke(iwm, displayId, 0);
                // Ignore fixed phone portrait orientation requests on desktop virtual displays so apps
                // (e.g. Google Lens / Camera) fill landscape windows cleanly without grey letterbox bars!
                try {
                    iwm.getClass().getMethod("setIgnoreOrientationRequest", int.class, boolean.class)
                            .invoke(iwm, displayId, true);
                } catch (Throwable ignored) {}
                mImePolicyDisplays.put(displayId, Boolean.TRUE);
                Slog.i(TAG, "Set DISPLAY_IME_POLICY_LOCAL + ignoreOrientationRequest on display=" + displayId);
            }
        } catch (Throwable t) {
            Slog.w(TAG, "setDisplayImePolicy failed display=" + displayId, t);
        }
    }

    private void syncTaskLeash(int taskId, int displayId, Rect bounds) {
        SurfaceControl leash = mLeashes.get(taskId);
        if (leash == null || !leash.isValid()) return;
        try {
            // On dedicated per-window virtual displays (displayId != 0), ALWAYS pin the task
            // leash to (0, 0) with identity matrix and no stale window crop. Otherwise a freeform
            // task originally spawned at e.g. (829, 249) or (27, 27) on Display 0 keeps its old
            // SurfaceControl translation after migrating to EMU_display_N, pushing the app off-screen!
            float lx = (displayId != 0) ? 0f : (bounds != null ? bounds.left : 0f);
            float ly = (displayId != 0) ? 0f : (bounds != null ? bounds.top : 0f);
            SurfaceControl.Transaction tx = new SurfaceControl.Transaction();
            tx.setPosition(leash, lx, ly);
            tx.setMatrix(leash, 1f, 0f, 0f, 1f);
            tx.setWindowCrop(leash, (Rect) null);
            tx.setCornerRadius(leash, 0f);
            tx.show(leash);
            tx.apply();
        } catch (Throwable t) {
            Slog.w(TAG, "syncTaskLeash failed task=" + taskId, t);
        }
    }

    private static Rect extractTaskBounds(ActivityManager.RunningTaskInfo ti) {
        try {
            if (ti != null && ti.configuration != null && ti.configuration.windowConfiguration != null) {
                Rect wb = ti.configuration.windowConfiguration.getBounds();
                if (wb != null && !wb.isEmpty()) return new Rect(wb);
            }
        } catch (Throwable ignored) {}
        return null;
    }

    @Override
    public void onTaskAppeared(ActivityManager.RunningTaskInfo taskInfo, SurfaceControl leash) {
        if (isIgnoredTask(taskInfo)) return;
        if (leash != null && leash.isValid()) {
            mLeashes.put(taskInfo.taskId, leash);
        }
        mTasks.put(taskInfo.taskId, taskInfo);
        if (taskInfo.displayId != 0 && taskInfo.token != null) {
            ensureLocalImePolicy(taskInfo.displayId);
        }
        syncTaskLeash(taskInfo.taskId, taskInfo.displayId, extractTaskBounds(taskInfo));
        Slog.i(TAG, "onTaskAppeared taskId=" + taskInfo.taskId + " disp=" + taskInfo.displayId + " pkg="
                + (taskInfo.baseActivity != null ? taskInfo.baseActivity.getPackageName() : "?"));
        sendWindowEvent(1 /* CreateTopLevelWindow */, 2, taskInfo);
    }

    @Override
    public void onTaskInfoChanged(ActivityManager.RunningTaskInfo taskInfo) {
        if (isIgnoredTask(taskInfo)) return;
        mTasks.put(taskInfo.taskId, taskInfo);
        if (taskInfo.displayId != 0 && taskInfo.token != null) {
            ensureLocalImePolicy(taskInfo.displayId);
        }
        syncTaskLeash(taskInfo.taskId, taskInfo.displayId, extractTaskBounds(taskInfo));
        sendWindowEvent(2 /* UpdateAndroidWindow */, 3, taskInfo);
    }

    @Override
    public void onTaskVanished(ActivityManager.RunningTaskInfo taskInfo) {
        if (taskInfo == null || taskInfo.taskId <= 2) return;
        mTasks.remove(taskInfo.taskId);
        mLeashes.remove(taskInfo.taskId);
        Slog.i(TAG, "onTaskVanished taskId=" + taskInfo.taskId);
        byte[] rm = new OpenWsaProto.Writer().tagVarint(1, taskInfo.taskId).toByteArray();
        byte[] payload = new OpenWsaProto.Writer().tagVarint(1, 5 /* RemoveWindow */).tagBytes(6, rm).toByteArray();
        mChannel.sendCall(payload);
    }

    @Override
    public void onBackPressedOnTaskRoot(ActivityManager.RunningTaskInfo taskInfo) {
        if (taskInfo == null || taskInfo.taskId <= 2) return;
        try {
            ActivityTaskManager.getService().removeTask(taskInfo.taskId);
        } catch (Throwable t) {
            Slog.w(TAG, "removeTask on back failed: " + taskInfo.taskId, t);
        }
    }

    private void handleHostShellMessage(OpenWsaVsockChannel ch, OpenWsaProto.ApiMsg msg) {
        if (msg.isReply || msg.payload == null) return;
        List<OpenWsaProto.Field> fields = OpenWsaProto.parse(msg.payload);
        int msgType = (int) OpenWsaProto.getVarint(fields, 1, 0);

        try {
            if (msgType == 2) { // UpdateAndroidWindow { 3: { 1: WindowInfo { 1: taskId, 3: Bounds } } }
                byte[] wrap = OpenWsaProto.getBytes(fields, 3);
                if (wrap != null) {
                    byte[] wi = OpenWsaProto.getBytes(OpenWsaProto.parse(wrap), 1);
                    if (wi != null) {
                        List<OpenWsaProto.Field> wf = OpenWsaProto.parse(wi);
                        int taskId = (int) OpenWsaProto.getVarint(wf, 1, 0);
                        byte[] bb = OpenWsaProto.getBytes(wf, 3);
                        if (taskId > 2 && bb != null) {
                            List<OpenWsaProto.Field> bf = OpenWsaProto.parse(bb);
                            Rect r = new Rect(
                                    (int) OpenWsaProto.getVarint(bf, 1, 0),
                                    (int) OpenWsaProto.getVarint(bf, 2, 0),
                                    (int) OpenWsaProto.getVarint(bf, 3, 1280),
                                    (int) OpenWsaProto.getVarint(bf, 4, 720));
                            resizeTask(taskId, r);
                        }
                    }
                }
            } else if (msgType == 3) { // SetFocusedWindow { 4: { 1: taskId } }
                byte[] sf = OpenWsaProto.getBytes(fields, 4);
                if (sf != null) {
                    int taskId = (int) OpenWsaProto.getVarint(OpenWsaProto.parse(sf), 1, 0);
                    if (taskId > 2) focusTask(taskId);
                }
            } else if (msgType == 5) { // RemoveWindow { 6: { 1: taskId } }
                byte[] rm = OpenWsaProto.getBytes(fields, 6);
                if (rm != null) {
                    int taskId = (int) OpenWsaProto.getVarint(OpenWsaProto.parse(rm), 1, 0);
                    if (taskId > 2) {
                        ActivityTaskManager.getService().removeTask(taskId);
                    }
                }
            } else if (msgType == 7) { // OnWindowMinimized { 8: { 1: taskId, 2: minimized } }
                byte[] mm = OpenWsaProto.getBytes(fields, 8);
                if (mm != null) {
                    List<OpenWsaProto.Field> mf = OpenWsaProto.parse(mm);
                    int taskId = (int) OpenWsaProto.getVarint(mf, 1, 0);
                    boolean minimized = OpenWsaProto.getVarint(mf, 2, 0) != 0;
                    if (taskId > 2 && !minimized) {
                        focusTask(taskId);
                    }
                }
            } else if (msgType == 8) { // UpdateAndroidDisplayInfo { 9: { 1: params { 1: displayId, 3: stable, 4: max } } }
                byte[] info = OpenWsaProto.getBytes(fields, 9);
                if (info != null) {
                    byte[] params = OpenWsaProto.getBytes(OpenWsaProto.parse(info), 1);
                    if (params != null) {
                        List<OpenWsaProto.Field> pf = OpenWsaProto.parse(params);
                        long wsaDispId = OpenWsaProto.getVarint(pf, 1, 0);
                        int androidDispId = resolveAndroidDisplayIdFromPhysical(wsaDispId);
                        Rect sb = parseBounds(OpenWsaProto.getBytes(pf, 3));
                        Rect mb = parseBounds(OpenWsaProto.getBytes(pf, 4));
                        updateSystemServerDisplayBounds(androidDispId, sb, mb);
                    }
                }
            }
        } catch (Throwable t) {
            Slog.w(TAG, "Error handling host Shell msgType=" + msgType, t);
        }

        byte[] rep = new OpenWsaProto.Writer().tagVarint(1, msgType).toByteArray();
        ch.sendReply(msg.callId, 0, rep);
    }

    private static Rect parseBounds(byte[] bb) {
        if (bb == null) return new Rect(0, 0, 1920, 1080);
        List<OpenWsaProto.Field> bf = OpenWsaProto.parse(bb);
        return new Rect(
                (int) OpenWsaProto.getVarint(bf, 1, 0),
                (int) OpenWsaProto.getVarint(bf, 2, 0),
                (int) OpenWsaProto.getVarint(bf, 3, 1920),
                (int) OpenWsaProto.getVarint(bf, 4, 1080));
    }

    private void resizeTask(int taskId, Rect bounds) {
        ActivityManager.RunningTaskInfo ti = mTasks.get(taskId);
        if (ti == null || ti.token == null) return;
        try {
            WindowContainerToken tok = ti.token;
            WindowContainerTransaction wct = new WindowContainerTransaction();
            // Dedicated virtual displays are fixed at full monitor resolution (e.g. 1920x1080)
            // with zero hardware display hotplugs on resize; anchor the task as FREEFORM at
            // [0, 0, w, h] so Android reflows live at 60 FPS without tearing down SurfaceFlinger!
            Rect target = (ti.displayId != 0)
                    ? new Rect(0, 0, Math.max(240, bounds.width()), Math.max(240, bounds.height()))
                    : bounds;
            wct.setWindowingMode(tok, WINDOWING_MODE_FREEFORM);
            wct.setBounds(tok, target);
            mOrganizer.applyTransaction(wct);
            syncTaskLeash(taskId, ti.displayId, target);
        } catch (Throwable t) {
            Slog.w(TAG, "resizeTask failed task=" + taskId, t);
        }
    }

    private void focusTask(int taskId) {
        try {
            IActivityTaskManager atm = ActivityTaskManager.getService();
            try {
                Method m = atm.getClass().getMethod("setFocusedTask", int.class);
                m.invoke(atm, taskId);
            } catch (Throwable ignored) {}
        } catch (Throwable t) {
            Slog.w(TAG, "focusTask failed task=" + taskId, t);
        }
    }

    private void updateSystemServerDisplayBounds(int displayId, Rect stable, Rect max) {
        try {
            IBinder b = ServiceManager.getService("com.microsoft.windows.service.IWsaSystemServer");
            if (b == null) return;
            android.os.Parcel data = android.os.Parcel.obtain();
            android.os.Parcel reply = android.os.Parcel.obtain();
            try {
                data.writeInterfaceToken("com.microsoft.windows.service.IWsaSystemServer");
                data.writeInt(displayId);
                writeBoundsParcelable(data, stable);
                writeBoundsParcelable(data, max);
                b.transact(IBinder.FIRST_CALL_TRANSACTION, data, reply, 0);
                reply.readException();
            } finally {
                reply.recycle();
                data.recycle();
            }
        } catch (Throwable t) {
            Slog.w(TAG, "updateSystemServerDisplayBounds failed", t);
        }
    }

    private static void writeBoundsParcelable(android.os.Parcel p, Rect r) {
        p.writeInt(1);
        int sp = p.dataPosition();
        p.writeInt(0);
        p.writeInt(r.left);
        p.writeInt(r.top);
        p.writeInt(r.right);
        p.writeInt(r.bottom);
        int ep = p.dataPosition();
        p.setDataPosition(sp);
        p.writeInt(ep - sp);
        p.setDataPosition(ep);
    }
}
