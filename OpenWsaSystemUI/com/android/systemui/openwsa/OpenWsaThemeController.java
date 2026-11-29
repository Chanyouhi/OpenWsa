package com.android.systemui.openwsa;

import android.app.IUiModeManager;
import android.content.Context;
import android.content.om.FabricatedOverlay;
import android.content.om.IOverlayManager;
import android.content.om.OverlayManagerTransaction;
import android.graphics.Color;
import android.os.ServiceManager;
import android.provider.Settings;
import android.util.Slog;
import android.util.TypedValue;

/**
 * Dynamic Material You (Android 15 FabricatedOverlay) + Dark/Light Mode Controller.
 * Breaks WSA's hardcoded #0078D4 lock by generating full 5x13 Material 3 tonal palettes
 * (system_accent1/2/3 + system_neutral1/2) from any Windows 11 accent color and committing
 * them directly to Android's OverlayManagerService.
 */
public final class OpenWsaThemeController {
    private static final String TAG = "OpenWsaTheme";
    private static final String KEY_ACCENT_HEX = "openwsa_accent_hex";
    private static final String KEY_DARK_MODE = "openwsa_dark_mode";
    private static final int DEFAULT_ACCENT = 0xFF0078D4; // Windows 11 default blue

    // Standard Android 15 Material You tonal stops (0 = white, 1000 = black)
    private static final int[] TONES = {
            0, 10, 50, 100, 200, 300, 400, 500, 600, 700, 800, 900, 1000
    };

    private final Context mContext;
    private volatile int mCurrentAccent = DEFAULT_ACCENT;
    private volatile boolean mDarkMode = false;

    public OpenWsaThemeController(Context context) {
        mContext = context;
    }

    public void initDefault() {
        try {
            String savedHex = Settings.Secure.getString(mContext.getContentResolver(), KEY_ACCENT_HEX);
            int savedDark = Settings.Secure.getInt(mContext.getContentResolver(), KEY_DARK_MODE, -1);
            int argb = parseHexColor(savedHex, DEFAULT_ACCENT);
            applyAccentColor(argb, false);
            if (savedDark >= 0) {
                applyDarkMode(savedDark != 0, false);
            }
        } catch (Throwable t) {
            Slog.w(TAG, "initDefault failed", t);
        }
    }

    public synchronized boolean applyTheme(String hexColor, Boolean darkMode) {
        boolean ok = true;
        if (hexColor != null && !hexColor.isEmpty()) {
            int argb = parseHexColor(hexColor, mCurrentAccent);
            ok &= applyAccentColor(argb, true);
        }
        if (darkMode != null) {
            ok &= applyDarkMode(darkMode.booleanValue(), true);
        }
        return ok;
    }

    public int getCurrentAccent() {
        return mCurrentAccent;
    }

    public String getCurrentAccentHex() {
        return String.format("%06X", mCurrentAccent & 0xFFFFFF);
    }

    public boolean isDarkMode() {
        return mDarkMode;
    }

    public synchronized boolean applyAccentColor(int argb, boolean persist) {
        argb |= 0xFF000000;
        mCurrentAccent = argb;
        try {
            IOverlayManager om = IOverlayManager.Stub.asInterface(
                    ServiceManager.getService(Context.OVERLAY_SERVICE));
            if (om == null) {
                Slog.w(TAG, "OverlayManagerService unavailable");
                return false;
            }

            float[] hsl = new float[3];
            rgbToHsl(Color.red(argb), Color.green(argb), Color.blue(argb), hsl);
            float baseHue = hsl[0];
            float baseSat = Math.max(0.28f, Math.min(0.92f, hsl[1]));

            // Accent 1: primary brand hue; Accent 2: muted companion; Accent 3: +60deg analogous tertiary
            float sat1 = baseSat;
            float sat2 = Math.max(0.14f, baseSat * 0.36f);
            float hue3 = (baseHue + 60.0f) % 360.0f;
            float sat3 = Math.max(0.24f, baseSat * 0.58f);
            float satN1 = Math.min(0.06f, baseSat * 0.08f);
            float satN2 = Math.min(0.11f, baseSat * 0.14f);

            int[] accent1 = buildTonalRamp(baseHue, sat1);
            int[] accent2 = buildTonalRamp(baseHue, sat2);
            int[] accent3 = buildTonalRamp(hue3, sat3);
            // Neutral 1: near-achromatic tinted surface; Neutral 2: slightly warmer/cooler tinted outline/surface-variant
            int[] neutral1 = buildTonalRamp(baseHue, satN1);
            int[] neutral2 = buildTonalRamp(baseHue, satN2);

            FabricatedOverlay accentOverlay = new FabricatedOverlay.Builder(
                    "com.android.systemui", "accent", "android")
                    .build();
            putPalette(accentOverlay, "system_accent1", accent1);
            putPalette(accentOverlay, "system_accent2", accent2);
            putPalette(accentOverlay, "system_accent3", accent3);
            putMaterial3AccentTokens(accentOverlay, accent1, accent2, accent3, neutral2);

            FabricatedOverlay neutralOverlay = new FabricatedOverlay.Builder(
                    "com.android.systemui", "neutral", "android")
                    .build();
            putPalette(neutralOverlay, "system_neutral1", neutral1);
            putPalette(neutralOverlay, "system_neutral2", neutral2);
            putMaterial3NeutralTokens(neutralOverlay, baseHue, satN1, neutral1, neutral2, accent1);

            OverlayManagerTransaction tx = new OverlayManagerTransaction.Builder()
                    .registerFabricatedOverlay(accentOverlay)
                    .registerFabricatedOverlay(neutralOverlay)
                    .setEnabled(accentOverlay.getIdentifier(), true, 0)
                    .setEnabled(neutralOverlay.getIdentifier(), true, 0)
                    .build();
            om.commit(tx);

            if (persist) {
                try {
                    Settings.Secure.putString(mContext.getContentResolver(), KEY_ACCENT_HEX, getCurrentAccentHex());
                } catch (Throwable ignored) {
                }
            }
            Slog.i(TAG, "Applied Material You dynamic theme #" + getCurrentAccentHex());
            return true;
        } catch (Throwable t) {
            Slog.e(TAG, "applyAccentColor failed for #" + String.format("%06X", argb & 0xFFFFFF), t);
            return false;
        }
    }

    public synchronized boolean applyDarkMode(boolean dark, boolean persist) {
        mDarkMode = dark;
        try {
            IUiModeManager uiMode = IUiModeManager.Stub.asInterface(
                    ServiceManager.getService(Context.UI_MODE_SERVICE));
            if (uiMode == null) {
                return false;
            }
            // UiModeManager.MODE_NIGHT_YES = 2, MODE_NIGHT_NO = 1
            uiMode.setNightMode(dark ? 2 : 1);
            if (persist) {
                try {
                    Settings.Secure.putInt(mContext.getContentResolver(), KEY_DARK_MODE, dark ? 1 : 0);
                } catch (Throwable ignored) {
                }
            }
            Slog.i(TAG, "Applied Android night mode=" + (dark ? "DARK" : "LIGHT"));
            return true;
        } catch (Throwable t) {
            Slog.e(TAG, "applyDarkMode failed", t);
            return false;
        }
    }

    private static void putPalette(FabricatedOverlay overlay, String prefix, int[] colors) {
        for (int i = 0; i < TONES.length; i++) {
            String resName = "android:color/" + prefix + "_" + TONES[i];
            overlay.setResourceValue(resName, TypedValue.TYPE_INT_COLOR_ARGB8, colors[i], null);
        }
    }

    private static void putColor(FabricatedOverlay overlay, String name, int argb) {
        overlay.setResourceValue("android:color/" + name, TypedValue.TYPE_INT_COLOR_ARGB8, argb, null);
    }

    // Indices in buildTonalRamp(): 0=tone100, 1=99, 2=95, 3=90, 4=80, 5=70, 6=60, 7=50, 8=40, 9=30, 10=20, 11=10, 12=0
    private static void putMaterial3AccentTokens(
            FabricatedOverlay ov, int[] a1, int[] a2, int[] a3, int[] n2) {
        // Legacy & device default accents
        putColor(ov, "accent_device_default", a1[7]);
        putColor(ov, "accent_device_default_light", a1[8]);
        putColor(ov, "accent_device_default_dark", a1[4]);
        putColor(ov, "system_notification_accent_color", a1[8]);

        // Material 3 Primary (light & dark)
        putColor(ov, "system_primary_light", a1[8]);
        putColor(ov, "system_on_primary_light", a1[0]);
        putColor(ov, "system_primary_container_light", a1[3]);
        putColor(ov, "system_on_primary_container_light", a1[11]);
        putColor(ov, "system_inverse_primary_light", a1[4]);

        putColor(ov, "system_primary_dark", a1[4]);
        putColor(ov, "system_on_primary_dark", a1[10]);
        putColor(ov, "system_primary_container_dark", a1[9]);
        putColor(ov, "system_on_primary_container_dark", a1[3]);
        putColor(ov, "system_inverse_primary_dark", a1[8]);

        putColor(ov, "system_primary_fixed", a1[3]);
        putColor(ov, "system_primary_fixed_dim", a1[4]);
        putColor(ov, "system_on_primary_fixed", a1[11]);
        putColor(ov, "system_on_primary_fixed_variant", a1[9]);

        // Material 3 Secondary (light & dark)
        putColor(ov, "system_secondary_light", a2[8]);
        putColor(ov, "system_on_secondary_light", a2[0]);
        putColor(ov, "system_secondary_container_light", a2[3]);
        putColor(ov, "system_on_secondary_container_light", a2[11]);

        putColor(ov, "system_secondary_dark", a2[4]);
        putColor(ov, "system_on_secondary_dark", a2[10]);
        putColor(ov, "system_secondary_container_dark", a2[9]);
        putColor(ov, "system_on_secondary_container_dark", a2[3]);

        putColor(ov, "system_secondary_fixed", a2[3]);
        putColor(ov, "system_secondary_fixed_dim", a2[4]);
        putColor(ov, "system_on_secondary_fixed", a2[11]);
        putColor(ov, "system_on_secondary_fixed_variant", a2[9]);

        // Material 3 Tertiary (light & dark)
        putColor(ov, "system_tertiary_light", a3[8]);
        putColor(ov, "system_on_tertiary_light", a3[0]);
        putColor(ov, "system_tertiary_container_light", a3[3]);
        putColor(ov, "system_on_tertiary_container_light", a3[11]);

        putColor(ov, "system_tertiary_dark", a3[4]);
        putColor(ov, "system_on_tertiary_dark", a3[10]);
        putColor(ov, "system_tertiary_container_dark", a3[9]);
        putColor(ov, "system_on_tertiary_container_dark", a3[3]);

        putColor(ov, "system_tertiary_fixed", a3[3]);
        putColor(ov, "system_tertiary_fixed_dim", a3[4]);
        putColor(ov, "system_on_tertiary_fixed", a3[11]);
        putColor(ov, "system_on_tertiary_fixed_variant", a3[9]);

        // Control & tint tokens (Settings switches, checkboxes, ripples)
        putColor(ov, "system_control_activated_light", a1[8]);
        putColor(ov, "system_control_activated_dark", a1[4]);
        putColor(ov, "system_control_normal_light", n2[9]);
        putColor(ov, "system_control_normal_dark", n2[4]);
        putColor(ov, "system_control_highlight_light", (0x33 << 24) | (a1[8] & 0x00FFFFFF));
        putColor(ov, "system_control_highlight_dark", (0x33 << 24) | (a1[4] & 0x00FFFFFF));
        putColor(ov, "system_surface_tint_light", a1[8]);
        putColor(ov, "system_surface_tint_dark", a1[4]);

        // Palette key & brand tokens
        putColor(ov, "system_palette_key_color_primary_light", a1[7]);
        putColor(ov, "system_palette_key_color_primary_dark", a1[7]);
        putColor(ov, "system_palette_key_color_secondary_light", a2[7]);
        putColor(ov, "system_palette_key_color_secondary_dark", a2[7]);
        putColor(ov, "system_palette_key_color_tertiary_light", a3[7]);
        putColor(ov, "system_palette_key_color_tertiary_dark", a3[7]);
        putColor(ov, "system_brand_a_light", a1[8]);
        putColor(ov, "system_brand_a_dark", a1[4]);
        putColor(ov, "system_brand_b_light", a2[8]);
        putColor(ov, "system_brand_b_dark", a2[4]);
        putColor(ov, "system_brand_c_light", a3[8]);
        putColor(ov, "system_brand_c_dark", a3[4]);
        putColor(ov, "system_brand_d_light", a1[6]);
        putColor(ov, "system_brand_d_dark", a1[3]);
    }

    private static int toneColor(float hue, float sat, float lightness) {
        float edgeFactor = 1.0f - Math.abs(lightness - 0.50f) * 0.45f;
        float s = Math.max(0.0f, Math.min(1.0f, sat * edgeFactor));
        return hslToArgb(hue, s, lightness);
    }

    private static void putMaterial3NeutralTokens(
            FabricatedOverlay ov, float baseHue, float satN1, int[] n1, int[] n2, int[] a1) {
        // Light surfaces
        int surfL = toneColor(baseHue, satN1, 0.98f);
        putColor(ov, "system_background_light", surfL);
        putColor(ov, "system_surface_light", surfL);
        putColor(ov, "system_surface_bright_light", surfL);
        putColor(ov, "system_surface_dim_light", toneColor(baseHue, satN1, 0.87f));
        putColor(ov, "system_surface_container_lowest_light", n1[0]);
        putColor(ov, "system_surface_container_low_light", toneColor(baseHue, satN1, 0.96f));
        putColor(ov, "system_surface_container_light", toneColor(baseHue, satN1, 0.94f));
        putColor(ov, "system_surface_container_high_light", toneColor(baseHue, satN1, 0.92f));
        putColor(ov, "system_surface_container_highest_light", n1[3]);
        putColor(ov, "system_on_background_light", n1[11]);
        putColor(ov, "system_on_surface_light", n1[11]);
        putColor(ov, "system_surface_variant_light", n2[3]);
        putColor(ov, "system_on_surface_variant_light", n2[9]);
        putColor(ov, "system_outline_light", n2[7]);
        putColor(ov, "system_outline_variant_light", n2[4]);
        putColor(ov, "system_inverse_surface_light", n1[10]);
        putColor(ov, "system_inverse_on_surface_light", n1[2]);
        putColor(ov, "system_widget_background_light", toneColor(baseHue, satN1, 0.94f));

        // Dark surfaces
        int surfD = toneColor(baseHue, satN1, 0.06f);
        putColor(ov, "system_background_dark", surfD);
        putColor(ov, "system_surface_dark", surfD);
        putColor(ov, "system_surface_dim_dark", surfD);
        putColor(ov, "system_surface_bright_dark", toneColor(baseHue, satN1, 0.24f));
        putColor(ov, "system_surface_container_lowest_dark", toneColor(baseHue, satN1, 0.04f));
        putColor(ov, "system_surface_container_low_dark", n1[11]);
        putColor(ov, "system_surface_container_dark", toneColor(baseHue, satN1, 0.12f));
        putColor(ov, "system_surface_container_high_dark", toneColor(baseHue, satN1, 0.17f));
        putColor(ov, "system_surface_container_highest_dark", toneColor(baseHue, satN1, 0.22f));
        putColor(ov, "system_on_background_dark", n1[3]);
        putColor(ov, "system_on_surface_dark", n1[3]);
        putColor(ov, "system_surface_variant_dark", n2[9]);
        putColor(ov, "system_on_surface_variant_dark", n2[4]);
        putColor(ov, "system_outline_dark", n2[6]);
        putColor(ov, "system_outline_variant_dark", n2[9]);
        putColor(ov, "system_inverse_surface_dark", n1[3]);
        putColor(ov, "system_inverse_on_surface_dark", n1[10]);
        putColor(ov, "system_widget_background_dark", toneColor(baseHue, satN1, 0.12f));

        // Neutral palette key colors
        putColor(ov, "system_palette_key_color_neutral_light", n1[7]);
        putColor(ov, "system_palette_key_color_neutral_dark", n1[7]);
        putColor(ov, "system_palette_key_color_neutral_variant_light", n2[7]);
        putColor(ov, "system_palette_key_color_neutral_variant_dark", n2[7]);
    }

    private static int[] buildTonalRamp(float hue, float sat) {
        // Material 3 lightness curve corresponding to tones: 0, 10, 50, 100, 200, 300, 400, 500, 600, 700, 800, 900, 1000
        final float[] lightness = {
                1.00f, 0.99f, 0.95f, 0.90f, 0.80f, 0.70f, 0.60f, 0.49f, 0.39f, 0.29f, 0.19f, 0.10f, 0.00f
        };
        int[] out = new int[TONES.length];
        for (int i = 0; i < TONES.length; i++) {
            if (i == 0) {
                out[i] = 0xFFFFFFFF;
            } else if (i == TONES.length - 1) {
                out[i] = 0xFF000000;
            } else {
                // Slightly reduce saturation at extreme lightness for natural Material You feel
                float l = lightness[i];
                float edgeFactor = 1.0f - Math.abs(l - 0.50f) * 0.45f;
                float s = Math.max(0.0f, Math.min(1.0f, sat * edgeFactor));
                out[i] = hslToArgb(hue, s, l);
            }
        }
        return out;
    }

    private static int parseHexColor(String hex, int fallback) {
        if (hex == null) {
            return fallback;
        }
        String s = hex.trim();
        if (s.startsWith("#")) {
            s = s.substring(1);
        }
        if (s.startsWith("0x") || s.startsWith("0X")) {
            s = s.substring(2);
        }
        try {
            if (s.length() == 6) {
                return 0xFF000000 | (int) Long.parseLong(s, 16);
            } else if (s.length() == 8) {
                return (int) Long.parseLong(s, 16);
            }
        } catch (NumberFormatException ignored) {
        }
        return fallback;
    }

    private static void rgbToHsl(int r, int g, int b, float[] outHsl) {
        float rf = r / 255f;
        float gf = g / 255f;
        float bf = b / 255f;
        float max = Math.max(rf, Math.max(gf, bf));
        float min = Math.min(rf, Math.min(gf, bf));
        float d = max - min;
        float h, s;
        float l = (max + min) / 2f;
        if (d == 0f) {
            h = 0f;
            s = 0f;
        } else {
            s = d / (1f - Math.abs(2f * l - 1f));
            if (max == rf) {
                h = ((gf - bf) / d) % 6f;
            } else if (max == gf) {
                h = (bf - rf) / d + 2f;
            } else {
                h = (rf - gf) / d + 4f;
            }
            h *= 60f;
            if (h < 0f) {
                h += 360f;
            }
        }
        outHsl[0] = h;
        outHsl[1] = Math.max(0f, Math.min(1f, s));
        outHsl[2] = Math.max(0f, Math.min(1f, l));
    }

    private static int hslToArgb(float h, float s, float l) {
        float c = (1f - Math.abs(2f * l - 1f)) * s;
        float x = c * (1f - Math.abs(((h / 60f) % 2f) - 1f));
        float m = l - c / 2f;
        float r = 0, g = 0, b = 0;
        if (h < 60f) {
            r = c; g = x; b = 0;
        } else if (h < 120f) {
            r = x; g = c; b = 0;
        } else if (h < 180f) {
            r = 0; g = c; b = x;
        } else if (h < 240f) {
            r = 0; g = x; b = c;
        } else if (h < 300f) {
            r = x; g = 0; b = c;
        } else {
            r = c; g = 0; b = x;
        }
        int ri = clamp255(Math.round((r + m) * 255f));
        int gi = clamp255(Math.round((g + m) * 255f));
        int bi = clamp255(Math.round((b + m) * 255f));
        return (0xFF << 24) | (ri << 16) | (gi << 8) | bi;
    }

    private static int clamp255(int v) {
        return Math.max(0, Math.min(255, v));
    }
}
