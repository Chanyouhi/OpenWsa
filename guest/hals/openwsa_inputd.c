/*
 * OpenWSA Native Input Daemon (openwsa_inputd)
 * Clean-room open-source replacement for Microsoft /vendor/bin/virtualinputservice.
 *
 * Connects directly to OpenWsaDeviceHost over AF_VSOCK (RCM control port 35002 ->
 * UserInputNative channel) with zero dependency on librcm.so, libapipipe.so, or
 * libprotobuf, creates /dev/uinput virtual keyboard & multi-touch touchscreen
 * with OpenWSA VID/PID (0x1D6B / 0x0100..0x0101), and injects sub-ms events.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef AF_VSOCK
#define AF_VSOCK 40
#endif
#ifndef VMADDR_CID_HOST
#define VMADDR_CID_HOST 2u
#endif
#ifndef VMADDR_CID_ANY
#define VMADDR_CID_ANY ((uint32_t)-1)
#endif
#ifndef VMADDR_PORT_ANY
#define VMADDR_PORT_ANY ((uint32_t)-1)
#endif

struct sockaddr_vm_compat {
    uint16_t svm_family;
    uint16_t svm_reserved1;
    uint32_t svm_port;
    uint32_t svm_cid;
    uint8_t  svm_zero[4];
};

static const uint32_t kHostRcmControlPort = 35002u;
static const uint16_t kOpenWsaVendorId    = 0x1D6Bu; /* Linux Foundation / OpenWSA */
static const uint16_t kOpenWsaTouchPid    = 0x0100u;
static const uint16_t kOpenWsaKbdPid      = 0x0101u;

static int g_kbd_fd = -1;
static int g_touch_fd = -1;
static uint32_t g_touch_w = 1920;
static uint32_t g_touch_h = 1080;
static int g_touch_active[10];

/* ---- Socket helpers ---- */
static int recv_exact(int fd, void* buf, size_t len) {
    uint8_t* p = (uint8_t*)buf;
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, p + got, len - got, 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return -1;
        }
        got += (size_t)n;
    }
    return 0;
}

static int send_exact(int fd, const void* buf, size_t len) {
    const uint8_t* p = (const uint8_t*)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return -1;
        }
        sent += (size_t)n;
    }
    return 0;
}

/* ---- Minimal protobuf varint / wire decoder ---- */
static int read_varint(const uint8_t* d, size_t len, size_t* pos, uint64_t* out) {
    uint64_t v = 0;
    int shift = 0;
    while (*pos < len && shift < 64) {
        uint8_t b = d[(*pos)++];
        v |= (uint64_t)(b & 0x7Fu) << shift;
        if ((b & 0x80u) == 0) {
            *out = v;
            return 1;
        }
        shift += 7;
    }
    return 0;
}

static int skip_field(const uint8_t* d, size_t len, size_t* pos, uint32_t wire) {
    uint64_t v = 0;
    switch (wire) {
    case 0: return read_varint(d, len, pos, &v);
    case 1: if (*pos + 8 > len) return 0; *pos += 8; return 1;
    case 2:
        if (!read_varint(d, len, pos, &v) || v > len - *pos) return 0;
        *pos += (size_t)v;
        return 1;
    case 5: if (*pos + 4 > len) return 0; *pos += 4; return 1;
    default: return 0;
    }
}

static size_t write_varint(uint8_t* dst, uint64_t v) {
    size_t n = 0;
    while (v >= 0x80u) {
        dst[n++] = (uint8_t)((v & 0x7Fu) | 0x80u);
        v >>= 7;
    }
    dst[n++] = (uint8_t)v;
    return n;
}

/* Send minimal ApiMessageHeader{ callId, isReply=1, returnCode=0 } reply */
static int send_api_reply(int fd, uint64_t call_id) {
    uint8_t pkt[32];
    size_t off = 4;
    pkt[off++] = 0x08u; /* field 1 varint: callId */
    off += write_varint(pkt + off, call_id);
    pkt[off++] = 0x10u; /* field 2 varint: isReply = 1 */
    pkt[off++] = 0x01u;
    uint32_t body_len = (uint32_t)(off - 4);
    memcpy(pkt, &body_len, 4);
    return send_exact(fd, pkt, off);
}

/* ---- /dev/uinput creation ---- */
static void emit_event(int fd, uint16_t type, uint16_t code, int32_t val) {
    if (fd < 0) return;
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = type;
    ev.code = code;
    ev.value = val;
    ssize_t r = write(fd, &ev, sizeof(ev));
    (void)r;
}

static int create_uinput_keyboard(void) {
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) return -1;

    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_EVBIT, EV_SYN);
    for (int k = 1; k < 256; ++k) {
        ioctl(fd, UI_SET_KEYBIT, k);
    }
    /* Android nav / media / app keys */
    static const int extra_keys[] = {
        KEY_HOMEPAGE, KEY_BACK, KEY_MENU, KEY_SEARCH, KEY_POWER,
        KEY_VOLUMEUP, KEY_VOLUMEDOWN, KEY_MUTE,
        KEY_PLAYPAUSE, KEY_NEXTSONG, KEY_PREVIOUSSONG, KEY_STOPCD,
        KEY_APPSELECT, KEY_SYSRQ
    };
    for (size_t i = 0; i < sizeof(extra_keys) / sizeof(extra_keys[0]); ++i) {
        ioctl(fd, UI_SET_KEYBIT, extra_keys[i]);
    }

    struct uinput_setup us;
    memset(&us, 0, sizeof(us));
    us.id.bustype = BUS_VIRTUAL;
    us.id.vendor  = kOpenWsaVendorId;
    us.id.product = kOpenWsaKbdPid;
    us.id.version = 1;
    /* Use OpenWSA name so Android InputReader loads standard AOSP Generic.kl
     * (Linux KEY_BACKSPACE=14 -> KEYCODE_DEL, etc.) instead of Microsoft's
     * legacy non-standard /vendor/usr/keylayout/virtual_keyboard.kl! */
    strncpy(us.name, "openwsa_keyboard", UINPUT_MAX_NAME_SIZE - 1);

    if (ioctl(fd, UI_DEV_SETUP, &us) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int create_uinput_touchscreen(uint32_t width, uint32_t height) {
    if (width < 64) width = 1920;
    if (height < 64) height = 1080;

    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) return -1;

    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_EVBIT, EV_ABS);
    ioctl(fd, UI_SET_EVBIT, EV_SYN);
    ioctl(fd, UI_SET_KEYBIT, BTN_TOUCH);
    ioctl(fd, UI_SET_PROPBIT, INPUT_PROP_DIRECT);

    ioctl(fd, UI_SET_ABSBIT, ABS_MT_SLOT);
    ioctl(fd, UI_SET_ABSBIT, ABS_MT_TRACKING_ID);
    ioctl(fd, UI_SET_ABSBIT, ABS_MT_POSITION_X);
    ioctl(fd, UI_SET_ABSBIT, ABS_MT_POSITION_Y);
    ioctl(fd, UI_SET_ABSBIT, ABS_MT_PRESSURE);

    struct uinput_abs_setup abs_cfg;
    memset(&abs_cfg, 0, sizeof(abs_cfg));
    abs_cfg.code = ABS_MT_SLOT;
    abs_cfg.absinfo.minimum = 0;
    abs_cfg.absinfo.maximum = 9;
    ioctl(fd, UI_ABS_SETUP, &abs_cfg);

    memset(&abs_cfg, 0, sizeof(abs_cfg));
    abs_cfg.code = ABS_MT_TRACKING_ID;
    abs_cfg.absinfo.minimum = 0;
    abs_cfg.absinfo.maximum = 65535;
    ioctl(fd, UI_ABS_SETUP, &abs_cfg);

    memset(&abs_cfg, 0, sizeof(abs_cfg));
    abs_cfg.code = ABS_MT_POSITION_X;
    abs_cfg.absinfo.minimum = 0;
    abs_cfg.absinfo.maximum = (int32_t)(width - 1);
    ioctl(fd, UI_ABS_SETUP, &abs_cfg);

    memset(&abs_cfg, 0, sizeof(abs_cfg));
    abs_cfg.code = ABS_MT_POSITION_Y;
    abs_cfg.absinfo.minimum = 0;
    abs_cfg.absinfo.maximum = (int32_t)(height - 1);
    ioctl(fd, UI_ABS_SETUP, &abs_cfg);

    memset(&abs_cfg, 0, sizeof(abs_cfg));
    abs_cfg.code = ABS_MT_PRESSURE;
    abs_cfg.absinfo.minimum = 0;
    abs_cfg.absinfo.maximum = 255;
    ioctl(fd, UI_ABS_SETUP, &abs_cfg);

    struct uinput_setup us;
    memset(&us, 0, sizeof(us));
    us.id.bustype = BUS_VIRTUAL;
    us.id.vendor  = kOpenWsaVendorId;
    us.id.product = kOpenWsaTouchPid;
    us.id.version = 1;
    strncpy(us.name, "virtual_touchscreen", UINPUT_MAX_NAME_SIZE - 1);

    if (ioctl(fd, UI_DEV_SETUP, &us) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
        close(fd);
        return -1;
    }
    g_touch_w = width;
    g_touch_h = height;
    memset(g_touch_active, 0, sizeof(g_touch_active));
    return fd;
}

/* ---- Windows Virtual-Key (VK_*) -> Linux input-event-codes KEY_* ---- */
static uint16_t vk_to_linux_key(uint32_t vk, uint32_t scan) {
    /* Letters A-Z (0x41..0x5A) */
    static const uint16_t kAlpha[26] = {
        KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J,
        KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T,
        KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z
    };
    if (vk >= 0x41 && vk <= 0x5A) return kAlpha[vk - 0x41];

    /* Digits 0-9 (0x30..0x39) */
    static const uint16_t kDigit[10] = {
        KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9
    };
    if (vk >= 0x30 && vk <= 0x39) return kDigit[vk - 0x30];

    /* F1-F12 (0x70..0x7B) */
    if (vk >= 0x70 && vk <= 0x79) return (uint16_t)(KEY_F1 + (vk - 0x70));
    if (vk == 0x7A) return KEY_F11;
    if (vk == 0x7B) return KEY_F12;

    switch (vk) {
    case 0x08: return KEY_BACKSPACE;
    case 0x09: return KEY_TAB;
    case 0x0D: return KEY_ENTER;
    case 0x10: return (scan == 0x36) ? KEY_RIGHTSHIFT : KEY_LEFTSHIFT;
    case 0x11: return KEY_LEFTCTRL;
    case 0x12: return KEY_LEFTALT;
    case 0x13: return KEY_PAUSE;
    case 0x14: return KEY_CAPSLOCK;
    case 0x1B: return KEY_ESC;
    case 0x20: return KEY_SPACE;
    case 0x21: return KEY_PAGEUP;
    case 0x22: return KEY_PAGEDOWN;
    case 0x23: return KEY_END;
    case 0x24: return KEY_HOME;
    case 0x25: return KEY_LEFT;
    case 0x26: return KEY_UP;
    case 0x27: return KEY_RIGHT;
    case 0x28: return KEY_DOWN;
    case 0x2C: return KEY_SYSRQ;
    case 0x2D: return KEY_INSERT;
    case 0x2E: return KEY_DELETE;
    case 0x5B: return KEY_LEFTMETA;
    case 0x5C: return KEY_RIGHTMETA;
    case 0x5D: return KEY_COMPOSE;
    case 0x60: return KEY_KP0;
    case 0x61: return KEY_KP1;
    case 0x62: return KEY_KP2;
    case 0x63: return KEY_KP3;
    case 0x64: return KEY_KP4;
    case 0x65: return KEY_KP5;
    case 0x66: return KEY_KP6;
    case 0x67: return KEY_KP7;
    case 0x68: return KEY_KP8;
    case 0x69: return KEY_KP9;
    case 0x6A: return KEY_KPASTERISK;
    case 0x6B: return KEY_KPPLUS;
    case 0x6D: return KEY_KPMINUS;
    case 0x6E: return KEY_KPDOT;
    case 0x6F: return KEY_KPSLASH;
    case 0x90: return KEY_NUMLOCK;
    case 0x91: return KEY_SCROLLLOCK;
    case 0xA0: return KEY_LEFTSHIFT;
    case 0xA1: return KEY_RIGHTSHIFT;
    case 0xA2: return KEY_LEFTCTRL;
    case 0xA3: return KEY_RIGHTCTRL;
    case 0xA4: return KEY_LEFTALT;
    case 0xA5: return KEY_RIGHTALT;
    case 0xA6: return KEY_BACK;
    case 0xAC: return KEY_HOMEPAGE;
    case 0xAD: return KEY_MUTE;
    case 0xAE: return KEY_VOLUMEDOWN;
    case 0xAF: return KEY_VOLUMEUP;
    case 0xB0: return KEY_NEXTSONG;
    case 0xB1: return KEY_PREVIOUSSONG;
    case 0xB2: return KEY_STOPCD;
    case 0xB3: return KEY_PLAYPAUSE;
    case 0xBA: return KEY_SEMICOLON;
    case 0xBB: return KEY_EQUAL;
    case 0xBC: return KEY_COMMA;
    case 0xBD: return KEY_MINUS;
    case 0xBE: return KEY_DOT;
    case 0xBF: return KEY_SLASH;
    case 0xC0: return KEY_GRAVE;
    case 0xDB: return KEY_LEFTBRACE;
    case 0xDC: return KEY_BACKSLASH;
    case 0xDD: return KEY_RIGHTBRACE;
    case 0xDE: return KEY_APOSTROPHE;
    default:
        /* Fallback to PS/2 Set-1 scancode when valid */
        if (scan > 0 && scan < 128) return (uint16_t)scan;
        return 0;
    }
}

/* ---- Message handlers ---- */
static void handle_create_touchscreen(const uint8_t* d, size_t len) {
    uint32_t w = 1920, h = 1080;
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        if (!read_varint(d, len, &pos, &tag)) break;
        uint32_t fn = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7u);
        uint64_t v = 0;
        if (wt == 0 && read_varint(d, len, &pos, &v)) {
            if (fn == 1) w = (uint32_t)v;
            else if (fn == 2) h = (uint32_t)v;
        } else if (!skip_field(d, len, &pos, wt)) {
            break;
        }
    }
    if (g_touch_fd >= 0 && g_touch_w == w && g_touch_h == h) return;
    if (g_touch_fd >= 0) {
        ioctl(g_touch_fd, UI_DEV_DESTROY);
        close(g_touch_fd);
        g_touch_fd = -1;
    }
    g_touch_fd = create_uinput_touchscreen(w, h);
}

static void handle_touch_message(const uint8_t* d, size_t len) {
    if (g_touch_fd < 0) {
        g_touch_fd = create_uinput_touchscreen(g_touch_w, g_touch_h);
        if (g_touch_fd < 0) return;
    }
    uint32_t action = 0;
    uint32_t ptr_id = 0;
    float x = 0.0f, y = 0.0f, pressure = 1.0f;
    int has_ptr = 0;
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        if (!read_varint(d, len, &pos, &tag)) break;
        uint32_t fn = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7u);
        if (fn == 2 && wt == 0) {
            uint64_t v = 0;
            if (read_varint(d, len, &pos, &v)) action = (uint32_t)v;
        } else if (fn == 3 && wt == 2) {
            uint64_t sl = 0;
            if (!read_varint(d, len, &pos, &sl) || sl > len - pos) break;
            const uint8_t* p = d + pos;
            size_t plen = (size_t)sl, pp = 0;
            pos += plen;
            has_ptr = 1;
            while (pp < plen) {
                uint64_t ptag = 0;
                if (!read_varint(p, plen, &pp, &ptag)) break;
                uint32_t pfn = (uint32_t)(ptag >> 3), pwt = (uint32_t)(ptag & 7u);
                if (pfn == 1 && pwt == 0) {
                    uint64_t v = 0;
                    if (read_varint(p, plen, &pp, &v)) ptr_id = (uint32_t)v;
                } else if ((pfn == 2 || pfn == 3 || pfn == 6) && pwt == 5 && pp + 4 <= plen) {
                    float fv = 0.0f;
                    memcpy(&fv, p + pp, 4);
                    pp += 4;
                    if (pfn == 2) x = fv;
                    else if (pfn == 3) y = fv;
                    else if (pfn == 6) pressure = fv;
                } else if (!skip_field(p, plen, &pp, pwt)) {
                    break;
                }
            }
        } else if (!skip_field(d, len, &pos, wt)) {
            break;
        }
    }
    if (!has_ptr) return;

    int slot = (int)(ptr_id % 10u);
    int32_t ix = (int32_t)x;
    int32_t iy = (int32_t)y;
    if (ix < 0) ix = 0;
    if (iy < 0) iy = 0;
    if (ix >= (int32_t)g_touch_w) ix = (int32_t)g_touch_w - 1;
    if (iy >= (int32_t)g_touch_h) iy = (int32_t)g_touch_h - 1;
    int32_t ip = (int32_t)(pressure * 255.0f);
    if (ip < 1) ip = 1;
    if (ip > 255) ip = 255;

    emit_event(g_touch_fd, EV_ABS, ABS_MT_SLOT, slot);
    if (action == 0u || action == 2u) { /* InitialDown / IntermediateDown */
        g_touch_active[slot] = 1;
        emit_event(g_touch_fd, EV_ABS, ABS_MT_TRACKING_ID, (int32_t)(ptr_id + 1));
        emit_event(g_touch_fd, EV_ABS, ABS_MT_POSITION_X, ix);
        emit_event(g_touch_fd, EV_ABS, ABS_MT_POSITION_Y, iy);
        emit_event(g_touch_fd, EV_ABS, ABS_MT_PRESSURE, ip);
        if (action == 0u) emit_event(g_touch_fd, EV_KEY, BTN_TOUCH, 1);
    } else if (action == 4u) { /* Move */
        if (!g_touch_active[slot]) {
            g_touch_active[slot] = 1;
            emit_event(g_touch_fd, EV_ABS, ABS_MT_TRACKING_ID, (int32_t)(ptr_id + 1));
            emit_event(g_touch_fd, EV_KEY, BTN_TOUCH, 1);
        }
        emit_event(g_touch_fd, EV_ABS, ABS_MT_POSITION_X, ix);
        emit_event(g_touch_fd, EV_ABS, ABS_MT_POSITION_Y, iy);
        emit_event(g_touch_fd, EV_ABS, ABS_MT_PRESSURE, ip);
    } else { /* FinalUp (1) / IntermediateUp (3) / Cancel (5) */
        g_touch_active[slot] = 0;
        emit_event(g_touch_fd, EV_ABS, ABS_MT_TRACKING_ID, -1);
        if (action == 1u || action == 5u) emit_event(g_touch_fd, EV_KEY, BTN_TOUCH, 0);
    }
    emit_event(g_touch_fd, EV_SYN, SYN_REPORT, 0);
}

static void handle_keyboard_message(const uint8_t* d, size_t len) {
    if (g_kbd_fd < 0) {
        g_kbd_fd = create_uinput_keyboard();
        if (g_kbd_fd < 0) return;
    }
    uint32_t vk = 0, scan = 0;
    int down = 0;
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        if (!read_varint(d, len, &pos, &tag)) break;
        uint32_t fn = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7u);
        uint64_t v = 0;
        if (wt == 0 && read_varint(d, len, &pos, &v)) {
            if (fn == 1) vk = (uint32_t)v;
            else if (fn == 2) down = (v != 0);
            else if (fn == 5) scan = (uint32_t)v;
        } else if (!skip_field(d, len, &pos, wt)) {
            break;
        }
    }
    uint16_t linux_key = vk_to_linux_key(vk, scan);
    if (linux_key == 0) return;
    emit_event(g_kbd_fd, EV_KEY, linux_key, down ? 1 : 0);
    emit_event(g_kbd_fd, EV_SYN, SYN_REPORT, 0);
}

static void dispatch_native_msg(const uint8_t* d, size_t len) {
    uint32_t msg_type = 0;
    const uint8_t* sub = NULL;
    size_t sub_len = 0;
    uint32_t sub_fn = 0;
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        if (!read_varint(d, len, &pos, &tag)) break;
        uint32_t fn = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7u);
        if (fn == 1 && wt == 0) {
            uint64_t v = 0;
            if (read_varint(d, len, &pos, &v)) msg_type = (uint32_t)v;
        } else if ((fn == 2 || fn == 3 || fn == 4) && wt == 2) {
            uint64_t sl = 0;
            if (!read_varint(d, len, &pos, &sl) || sl > len - pos) break;
            sub = d + pos;
            sub_len = (size_t)sl;
            sub_fn = fn;
            pos += sub_len;
        } else if (!skip_field(d, len, &pos, wt)) {
            break;
        }
    }
    if (!sub) return;
    if (msg_type == 1u && sub_fn == 2u) handle_create_touchscreen(sub, sub_len);
    else if (msg_type == 2u && sub_fn == 3u) handle_touch_message(sub, sub_len);
    else if (msg_type == 3u && sub_fn == 4u) handle_keyboard_message(sub, sub_len);
}

/* Open a direct AF_VSOCK channel with OpenWsaDeviceHost RcmServer (zero librcm.so!) */
static int open_vsock_channel(const char* channel_name, int* out_ctrl_fd) {
    int srv = socket(AF_VSOCK, SOCK_STREAM, 0);
    if (srv < 0) return -1;

    struct sockaddr_vm_compat bind_sa;
    memset(&bind_sa, 0, sizeof(bind_sa));
    bind_sa.svm_family = AF_VSOCK;
    bind_sa.svm_cid    = VMADDR_CID_ANY;
    bind_sa.svm_port   = VMADDR_PORT_ANY;
    if (bind(srv, (struct sockaddr*)&bind_sa, sizeof(bind_sa)) != 0 || listen(srv, 4) != 0) {
        close(srv);
        return -1;
    }

    socklen_t slen = sizeof(bind_sa);
    if (getsockname(srv, (struct sockaddr*)&bind_sa, &slen) != 0) {
        close(srv);
        return -1;
    }
    uint32_t local_port = bind_sa.svm_port;

    int ctrl = socket(AF_VSOCK, SOCK_STREAM, 0);
    if (ctrl < 0) {
        close(srv);
        return -1;
    }
    struct sockaddr_vm_compat host_sa;
    memset(&host_sa, 0, sizeof(host_sa));
    host_sa.svm_family = AF_VSOCK;
    host_sa.svm_cid    = VMADDR_CID_HOST;
    host_sa.svm_port   = kHostRcmControlPort;
    if (connect(ctrl, (struct sockaddr*)&host_sa, sizeof(host_sa)) != 0) {
        close(ctrl);
        close(srv);
        return -1;
    }

    /* RcmServer createChannel packet: 6x uint32 header + name + NUL */
    uint32_t name_len = (uint32_t)strlen(channel_name);
    uint32_t total_size = 24u + name_len + 1u;
    uint8_t pkt[128];
    uint32_t hdr[6] = { total_size, 1u, 0u, local_port, name_len, 0u };
    memcpy(pkt, hdr, 24);
    memcpy(pkt + 24, channel_name, name_len + 1);
    if (send_exact(ctrl, pkt, total_size) != 0) {
        close(ctrl);
        close(srv);
        return -1;
    }

    int ch = accept(srv, NULL, NULL);
    close(srv);
    if (ch < 0) {
        close(ctrl);
        return -1;
    }
    *out_ctrl_fd = ctrl;
    return ch;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);

    /* Pre-create virtual keyboard so Android InputReader sees it immediately */
    g_kbd_fd = create_uinput_keyboard();
    g_touch_fd = create_uinput_touchscreen(g_touch_w, g_touch_h);

    uint8_t buf[65536];
    for (;;) {
        int ctrl_fd = -1;
        int ch = open_vsock_channel("UserInputNative", &ctrl_fd);
        if (ch < 0) {
            usleep(200000);
            continue;
        }

        for (;;) {
            uint32_t msg_len = 0;
            if (recv_exact(ch, &msg_len, 4) != 0 || msg_len == 0 || msg_len > sizeof(buf)) {
                break;
            }
            if (recv_exact(ch, buf, msg_len) != 0) {
                break;
            }

            /* Parse ApiMessageHeader { 1: callId, 2: isReply, 3: returnCode, 4: payload } */
            uint64_t call_id = 0;
            int is_reply = 0;
            const uint8_t* payload = NULL;
            size_t payload_len = 0;
            size_t pos = 0;
            while (pos < msg_len) {
                uint64_t tag = 0;
                if (!read_varint(buf, msg_len, &pos, &tag)) break;
                uint32_t fn = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7u);
                if (fn == 1 && wt == 0) {
                    read_varint(buf, msg_len, &pos, &call_id);
                } else if (fn == 2 && wt == 0) {
                    uint64_t b = 0;
                    if (read_varint(buf, msg_len, &pos, &b)) is_reply = (b != 0);
                } else if (fn == 4 && wt == 2) {
                    uint64_t pl = 0;
                    if (!read_varint(buf, msg_len, &pos, &pl) || pl > msg_len - pos) break;
                    payload = buf + pos;
                    payload_len = (size_t)pl;
                    pos += payload_len;
                } else if (!skip_field(buf, msg_len, &pos, wt)) {
                    break;
                }
            }

            if (!is_reply) {
                if (payload && payload_len > 0) {
                    dispatch_native_msg(payload, payload_len);
                }
                if (send_api_reply(ch, call_id) != 0) {
                    break;
                }
            }
        }

        close(ch);
        if (ctrl_fd >= 0) close(ctrl_fd);
        usleep(200000);
    }
    return 0;
}
