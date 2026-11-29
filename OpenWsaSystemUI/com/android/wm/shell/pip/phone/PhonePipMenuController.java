package com.android.wm.shell.pip.phone;

/**
 * Minimal binary-compatible listener interface expected by com.microsoft.windows.shell.WsaTaskManager.
 */
public class PhonePipMenuController {
    public interface Listener {
        void onEnterSplit();
        void onPipDismiss();
        void onPipExpand();
        void onPipMenuStateChangeFinish(int menuState);
        void onPipMenuStateChangeStart(int menuState, boolean resize, Runnable callback);
        void onPipShowMenu();
    }
}
