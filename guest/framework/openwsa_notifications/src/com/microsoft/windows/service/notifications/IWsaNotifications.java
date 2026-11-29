package com.microsoft.windows.service.notifications;

import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.RemoteException;

/**
 * OpenWSA clean-room open-source notification power-save allowlist Binder interface.
 */
public interface IWsaNotifications extends IInterface {
    String DESCRIPTOR = "com.microsoft.windows.service.notifications.IWsaNotifications";
    int VERSION = 1;
    String HASH = "notfrozen";

    void addPowerSaveTempAllowlistApp(
            String name, long duration, int userId, int reasonCode, String reason) throws RemoteException;
    int[] getAppIdTempAllowlist() throws RemoteException;
    int getAppStandbyBucket(String packageName, String callingPackage, int userId) throws RemoteException;
    int getInterfaceVersion() throws RemoteException;
    String getInterfaceHash() throws RemoteException;

    class Default implements IWsaNotifications {
        @Override
        public void addPowerSaveTempAllowlistApp(String name, long duration, int userId, int reasonCode, String reason) {}
        @Override
        public int[] getAppIdTempAllowlist() { return new int[0]; }
        @Override
        public int getAppStandbyBucket(String packageName, String callingPackage, int userId) { return 0; }
        @Override
        public int getInterfaceVersion() { return 0; }
        @Override
        public String getInterfaceHash() { return ""; }
        @Override
        public IBinder asBinder() { return null; }
    }

    abstract class Stub extends Binder implements IWsaNotifications {
        static final int TRANSACTION_addPowerSaveTempAllowlistApp = FIRST_CALL_TRANSACTION + 0;
        static final int TRANSACTION_getAppIdTempAllowlist = FIRST_CALL_TRANSACTION + 1;
        static final int TRANSACTION_getAppStandbyBucket = FIRST_CALL_TRANSACTION + 2;
        static final int TRANSACTION_getInterfaceVersion = FIRST_CALL_TRANSACTION + 16777214;
        static final int TRANSACTION_getInterfaceHash = FIRST_CALL_TRANSACTION + 16777213;

        public Stub() {
            attachInterface(this, DESCRIPTOR);
        }

        public static IWsaNotifications asInterface(IBinder obj) {
            if (obj == null) return null;
            IInterface iin = obj.queryLocalInterface(DESCRIPTOR);
            if (iin instanceof IWsaNotifications) return (IWsaNotifications) iin;
            return new Proxy(obj);
        }

        @Override
        public IBinder asBinder() { return this; }

        @Override
        public boolean onTransact(int code, Parcel data, Parcel reply, int flags) {
            try {
                if (code == INTERFACE_TRANSACTION) {
                    reply.writeString(DESCRIPTOR);
                    return true;
                } else if (code == TRANSACTION_addPowerSaveTempAllowlistApp) {
                    data.enforceInterface(DESCRIPTOR);
                    addPowerSaveTempAllowlistApp(
                            data.readString(), data.readLong(), data.readInt(), data.readInt(), data.readString());
                    reply.writeNoException();
                    return true;
                } else if (code == TRANSACTION_getAppIdTempAllowlist) {
                    data.enforceInterface(DESCRIPTOR);
                    int[] list = getAppIdTempAllowlist();
                    reply.writeNoException();
                    reply.writeIntArray(list);
                    return true;
                } else if (code == TRANSACTION_getAppStandbyBucket) {
                    data.enforceInterface(DESCRIPTOR);
                    int bucket = getAppStandbyBucket(data.readString(), data.readString(), data.readInt());
                    reply.writeNoException();
                    reply.writeInt(bucket);
                    return true;
                } else if (code == TRANSACTION_getInterfaceVersion) {
                    data.enforceInterface(DESCRIPTOR);
                    reply.writeNoException();
                    reply.writeInt(getInterfaceVersion());
                    return true;
                } else if (code == TRANSACTION_getInterfaceHash) {
                    data.enforceInterface(DESCRIPTOR);
                    reply.writeNoException();
                    reply.writeString(getInterfaceHash());
                    return true;
                }
                return super.onTransact(code, data, reply, flags);
            } catch (RemoteException e) {
                throw new RuntimeException(e);
            }
        }

        private static class Proxy implements IWsaNotifications {
            private final IBinder mRemote;
            Proxy(IBinder remote) { mRemote = remote; }
            @Override public IBinder asBinder() { return mRemote; }

            @Override
            public void addPowerSaveTempAllowlistApp(
                    String name, long duration, int userId, int reasonCode, String reason) throws RemoteException {
                Parcel data = Parcel.obtain();
                Parcel reply = Parcel.obtain();
                try {
                    data.writeInterfaceToken(DESCRIPTOR);
                    data.writeString(name);
                    data.writeLong(duration);
                    data.writeInt(userId);
                    data.writeInt(reasonCode);
                    data.writeString(reason);
                    mRemote.transact(TRANSACTION_addPowerSaveTempAllowlistApp, data, reply, 0);
                    reply.readException();
                } finally { reply.recycle(); data.recycle(); }
            }

            @Override
            public int[] getAppIdTempAllowlist() throws RemoteException {
                Parcel data = Parcel.obtain();
                Parcel reply = Parcel.obtain();
                try {
                    data.writeInterfaceToken(DESCRIPTOR);
                    mRemote.transact(TRANSACTION_getAppIdTempAllowlist, data, reply, 0);
                    reply.readException();
                    return reply.createIntArray();
                } finally { reply.recycle(); data.recycle(); }
            }

            @Override
            public int getAppStandbyBucket(String pkg, String caller, int uid) throws RemoteException {
                Parcel data = Parcel.obtain();
                Parcel reply = Parcel.obtain();
                try {
                    data.writeInterfaceToken(DESCRIPTOR);
                    data.writeString(pkg);
                    data.writeString(caller);
                    data.writeInt(uid);
                    mRemote.transact(TRANSACTION_getAppStandbyBucket, data, reply, 0);
                    reply.readException();
                    return reply.readInt();
                } finally { reply.recycle(); data.recycle(); }
            }

            @Override
            public int getInterfaceVersion() throws RemoteException {
                Parcel data = Parcel.obtain();
                Parcel reply = Parcel.obtain();
                try {
                    data.writeInterfaceToken(DESCRIPTOR);
                    mRemote.transact(TRANSACTION_getInterfaceVersion, data, reply, 0);
                    reply.readException();
                    return reply.readInt();
                } finally { reply.recycle(); data.recycle(); }
            }

            @Override
            public String getInterfaceHash() throws RemoteException {
                Parcel data = Parcel.obtain();
                Parcel reply = Parcel.obtain();
                try {
                    data.writeInterfaceToken(DESCRIPTOR);
                    mRemote.transact(TRANSACTION_getInterfaceHash, data, reply, 0);
                    reply.readException();
                    return reply.readString();
                } finally { reply.recycle(); data.recycle(); }
            }
        }
    }
}
