package com.microsoft.windows.service;

import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.RemoteException;

/**
 * OpenWSA clean-room open-source Binder interface for display bounds updates.
 */
public interface IWsaSystemServer extends IInterface {
    String DESCRIPTOR = "com.microsoft.windows.service.IWsaSystemServer";

    void updateDisplayBounds(int displayId, Bounds stableBounds, Bounds maximizedBounds)
            throws RemoteException;

    class Default implements IWsaSystemServer {
        @Override
        public void updateDisplayBounds(int displayId, Bounds stableBounds, Bounds maximizedBounds) {}

        @Override
        public IBinder asBinder() {
            return null;
        }
    }

    abstract class Stub extends Binder implements IWsaSystemServer {
        static final int TRANSACTION_updateDisplayBounds = IBinder.FIRST_CALL_TRANSACTION;

        public Stub() {
            attachInterface(this, DESCRIPTOR);
        }

        public static IWsaSystemServer asInterface(IBinder obj) {
            if (obj == null) return null;
            IInterface iin = obj.queryLocalInterface(DESCRIPTOR);
            if (iin instanceof IWsaSystemServer) {
                return (IWsaSystemServer) iin;
            }
            return new Proxy(obj);
        }

        @Override
        public IBinder asBinder() {
            return this;
        }

        @Override
        public boolean onTransact(int code, Parcel data, Parcel reply, int flags) {
            try {
                if (code == INTERFACE_TRANSACTION) {
                    reply.writeString(DESCRIPTOR);
                    return true;
                }
                if (code == TRANSACTION_updateDisplayBounds) {
                    data.enforceInterface(DESCRIPTOR);
                    int displayId = data.readInt();
                    Bounds stable = (data.readInt() != 0) ? (Bounds) Bounds.CREATOR.createFromParcel(data) : null;
                    Bounds maximized = (data.readInt() != 0) ? (Bounds) Bounds.CREATOR.createFromParcel(data) : null;
                    updateDisplayBounds(displayId, stable, maximized);
                    reply.writeNoException();
                    return true;
                }
                return super.onTransact(code, data, reply, flags);
            } catch (RemoteException e) {
                throw new RuntimeException(e);
            }
        }

        private static class Proxy implements IWsaSystemServer {
            private final IBinder mRemote;

            Proxy(IBinder remote) {
                mRemote = remote;
            }

            @Override
            public IBinder asBinder() {
                return mRemote;
            }

            @Override
            public void updateDisplayBounds(int displayId, Bounds stableBounds, Bounds maximizedBounds)
                    throws RemoteException {
                Parcel data = Parcel.obtain();
                Parcel reply = Parcel.obtain();
                try {
                    data.writeInterfaceToken(DESCRIPTOR);
                    data.writeInt(displayId);
                    if (stableBounds != null) {
                        data.writeInt(1);
                        stableBounds.writeToParcel(data, 0);
                    } else {
                        data.writeInt(0);
                    }
                    if (maximizedBounds != null) {
                        data.writeInt(1);
                        maximizedBounds.writeToParcel(data, 0);
                    } else {
                        data.writeInt(0);
                    }
                    mRemote.transact(TRANSACTION_updateDisplayBounds, data, reply, 0);
                    reply.readException();
                } finally {
                    reply.recycle();
                    data.recycle();
                }
            }
        }
    }
}
