package com.microsoft.windows.service;

import android.os.Parcel;
import android.os.Parcelable;

/**
 * OpenWSA clean-room open-source display bounds Parcelable.
 */
public class Bounds implements Parcelable {
    public int left;
    public int top;
    public int right;
    public int bottom;

    public Bounds() {}

    public Bounds(int left, int top, int right, int bottom) {
        this.left = left;
        this.top = top;
        this.right = right;
        this.bottom = bottom;
    }

    public static final Parcelable.Creator CREATOR = new Parcelable.Creator() {
        public Bounds createFromParcel(Parcel in) {
            Bounds b = new Bounds();
            b.readFromParcel(in);
            return b;
        }

        public Bounds[] newArray(int size) {
            return new Bounds[size];
        }
    };

    public int getStability() {
        return 0;
    }

    @Override
    public int describeContents() {
        return 0;
    }

    @Override
    public final void writeToParcel(Parcel dest, int flags) {
        int startPos = dest.dataPosition();
        dest.writeInt(0);
        dest.writeInt(left);
        dest.writeInt(top);
        dest.writeInt(right);
        dest.writeInt(bottom);
        int endPos = dest.dataPosition();
        dest.setDataPosition(startPos);
        dest.writeInt(endPos - startPos);
        dest.setDataPosition(endPos);
    }

    public final void readFromParcel(Parcel in) {
        int startPos = in.dataPosition();
        int size = in.readInt();
        if (size < 4) return;
        try {
            if (in.dataPosition() - startPos >= size) return;
            left = in.readInt();
            if (in.dataPosition() - startPos >= size) return;
            top = in.readInt();
            if (in.dataPosition() - startPos >= size) return;
            right = in.readInt();
            if (in.dataPosition() - startPos >= size) return;
            bottom = in.readInt();
        } finally {
            in.setDataPosition(startPos + size);
        }
    }
}
