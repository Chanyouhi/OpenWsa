package com.android.server;
import android.content.Context;
public abstract class SystemService {
    public static final int PHASE_THIRD_PARTY_APPS_CAN_START = 600;
    public SystemService(Context context) {}
    public abstract void onStart();
    public void onBootPhase(int phase) {}
}
