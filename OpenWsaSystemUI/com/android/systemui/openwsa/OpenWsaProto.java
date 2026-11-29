package com.android.systemui.openwsa;

import java.io.ByteArrayOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/**
 * Clean-room open-source minimal protobuf wire codec for OpenWSA direct AF_VSOCK channels.
 * Zero dependency on Microsoft librcm.so or generated protobuf jars.
 */
public final class OpenWsaProto {

    public static final class Writer {
        private final ByteArrayOutputStream mOut = new ByteArrayOutputStream(128);

        public void writeVarint(long v) {
            long u = v;
            while (true) {
                int b = (int) (u & 0x7FL);
                u >>>= 7;
                if (u != 0L) {
                    mOut.write(b | 0x80);
                } else {
                    mOut.write(b);
                    break;
                }
            }
        }

        public Writer tagVarint(int fn, long v) {
            writeVarint(((long) fn << 3) | 0L);
            writeVarint(v);
            return this;
        }

        public Writer tagBytes(int fn, byte[] data) {
            if (data == null) data = new byte[0];
            writeVarint(((long) fn << 3) | 2L);
            writeVarint(data.length);
            mOut.write(data, 0, data.length);
            return this;
        }

        public Writer tagString(int fn, String s) {
            byte[] b = (s != null) ? s.getBytes(StandardCharsets.UTF_8) : new byte[0];
            return tagBytes(fn, b);
        }

        public Writer tagFloat(int fn, float f) {
            int bits = Float.floatToRawIntBits(f);
            writeVarint(((long) fn << 3) | 5L);
            mOut.write(bits & 0xFF);
            mOut.write((bits >>> 8) & 0xFF);
            mOut.write((bits >>> 16) & 0xFF);
            mOut.write((bits >>> 24) & 0xFF);
            return this;
        }

        public byte[] toByteArray() {
            return mOut.toByteArray();
        }
    }

    public static final class Field {
        public final int fn;
        public final int wt;
        public final long varint;
        public final byte[] bytes;

        public Field(int fn, int wt, long varint, byte[] bytes) {
            this.fn = fn;
            this.wt = wt;
            this.varint = varint;
            this.bytes = bytes;
        }

        public String asString() {
            return bytes != null ? new String(bytes, StandardCharsets.UTF_8) : "";
        }
    }

    public static List<Field> parse(byte[] data) {
        List<Field> out = new ArrayList<>();
        if (data == null) return out;
        int pos = 0;
        int len = data.length;
        while (pos < len) {
            long[] tagRes = readVarint(data, pos, len);
            if (tagRes == null) break;
            long tag = tagRes[0];
            pos = (int) tagRes[1];
            int fn = (int) (tag >>> 3);
            int wt = (int) (tag & 7L);
            if (wt == 0) {
                long[] vr = readVarint(data, pos, len);
                if (vr == null) break;
                pos = (int) vr[1];
                out.add(new Field(fn, wt, vr[0], null));
            } else if (wt == 2) {
                long[] lr = readVarint(data, pos, len);
                if (lr == null) break;
                int bl = (int) lr[0];
                pos = (int) lr[1];
                if (bl < 0 || bl > len - pos) break;
                byte[] sub = new byte[bl];
                System.arraycopy(data, pos, sub, 0, bl);
                pos += bl;
                out.add(new Field(fn, wt, 0, sub));
            } else if (wt == 1) {
                if (pos + 8 > len) break;
                long bits = 0;
                for (int i = 0; i < 8; i++) bits |= ((long) (data[pos + i] & 0xFF)) << (i * 8);
                pos += 8;
                out.add(new Field(fn, wt, bits, null));
            } else if (wt == 5) {
                if (pos + 4 > len) break;
                long bits = (data[pos] & 0xFFL)
                        | ((data[pos + 1] & 0xFFL) << 8)
                        | ((data[pos + 2] & 0xFFL) << 16)
                        | ((data[pos + 3] & 0xFFL) << 24);
                pos += 4;
                out.add(new Field(fn, wt, bits, null));
            } else {
                break;
            }
        }
        return out;
    }

    private static long[] readVarint(byte[] d, int pos, int len) {
        long v = 0;
        int shift = 0;
        while (pos < len && shift < 64) {
            int b = d[pos++] & 0xFF;
            v |= (long) (b & 0x7F) << shift;
            if ((b & 0x80) == 0) {
                return new long[] { v, pos };
            }
            shift += 7;
        }
        return null;
    }

    public static long getVarint(List<Field> fields, int fn, long defVal) {
        for (Field f : fields) {
            if (f.fn == fn && f.wt == 0) return f.varint;
        }
        return defVal;
    }

    public static byte[] getBytes(List<Field> fields, int fn) {
        for (Field f : fields) {
            if (f.fn == fn && f.wt == 2) return f.bytes;
        }
        return null;
    }

    public static String getString(List<Field> fields, int fn, String defVal) {
        byte[] b = getBytes(fields, fn);
        return b != null ? new String(b, StandardCharsets.UTF_8) : defVal;
    }

    public static float getFloat(List<Field> fields, int fn, float defVal) {
        for (Field f : fields) {
            if (f.fn == fn && f.wt == 5) return Float.intBitsToFloat((int) f.varint);
        }
        return defVal;
    }

    public static byte[] buildApiCall(long callId, byte[] payload) {
        return new Writer()
                .tagVarint(1, callId)
                .tagVarint(2, 0)
                .tagVarint(3, 0)
                .tagBytes(4, payload)
                .toByteArray();
    }

    public static byte[] buildApiReply(long callId, int retCode, byte[] payload) {
        return new Writer()
                .tagVarint(1, callId)
                .tagVarint(2, 1)
                .tagVarint(3, retCode)
                .tagBytes(4, payload)
                .toByteArray();
    }

    public static final class ApiMsg {
        public long callId;
        public boolean isReply;
        public int retCode;
        public byte[] payload;
    }

    public static ApiMsg parseApiMessage(byte[] frame) {
        ApiMsg m = new ApiMsg();
        for (Field f : parse(frame)) {
            if (f.fn == 1 && f.wt == 0) m.callId = f.varint;
            else if (f.fn == 2 && f.wt == 0) m.isReply = (f.varint != 0);
            else if (f.fn == 3 && f.wt == 0) m.retCode = (int) f.varint;
            else if (f.fn == 4 && f.wt == 2) m.payload = f.bytes;
        }
        return m;
    }
}
