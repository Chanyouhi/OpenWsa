package org.openwsa.tts;

import android.content.Intent;
import android.provider.Settings;
import android.speech.tts.SynthesisCallback;
import android.speech.tts.SynthesisRequest;
import android.speech.tts.TextToSpeech;
import android.speech.tts.TextToSpeechService;
import android.util.Log;

import java.util.Locale;

/**
 * OpenWsa 语音桥 —— 一个「不发声」的 Android TTS 引擎。
 *
 * <p>它在客机里不做任何语音合成，只把 Android 真正发起的一次朗读原样交给宿主：
 * TalkBack（或任意 App 调用 TextToSpeech.speak）→ 本服务 → 广播给 SystemUI →
 * SystemUI 经 58532 桥接发 {@code TTS_SAY <base64>} → WsaClient → Tolk（NVDA / JAWS / SAPI）。
 *
 * <p>这样可以拿到 Windows/屏幕阅读器自己的声音与语言，和官方 WSA 的做法一致
 * （WSA 的 TalkBack 也是绑 UserApp 的 TTS 引擎、把文本交给 Windows 的声音），
 * 区别是这里交给 Tolk，因此说的是用户正在用的阅读器语音。
 *
 * <p>只有 Android 真的调用 TTS 时才会说：没有朗读请求就没有任何桥接输出。
 */
public final class OpenWsaTtsService extends TextToSpeechService {
    private static final String TAG = "OpenWsaTts";

    /** SystemUI 侧的接收方（OpenWsaSysUiBridge 内部注册）。 */
    public static final String SYSTEMUI_PACKAGE = "com.android.systemui";
    public static final String ACTION_SAY = "org.openwsa.tts.SAY";
    public static final String ACTION_STOP = "org.openwsa.tts.STOP";
    public static final String EXTRA_TEXT = "text";
    public static final String EXTRA_LOCALE = "locale";
    public static final String EXTRA_RATE = "rate";
    public static final String EXTRA_PITCH = "pitch";
    public static final String EXTRA_CALLER = "caller";

    /** 单条朗读的上限，避免一条超长文本把桥接行撑爆。 */
    private static final int MAX_TEXT_CHARS = 4000;

    @Override
    public void onCreate() {
        super.onCreate();
        ensureDefaultEngine();
    }

    /**
     * Make sure the system points at this engine when nothing usable is configured.
     *
     * <p>Runs before the first unlock too (the service is direct-boot aware): before the CE-stored
     * settings are readable {@link Settings.Secure} may return null, in which case TalkBack falls
     * back to the highest-ranked engine, i.e. this one. We only overwrite an empty value or one that
     * points at a package that is not installed, so a real engine choice is never taken away.
     */
    private void ensureDefaultEngine() {
        try {
            final String current = Settings.Secure.getString(getContentResolver(), "tts_default_synth");
            if (current != null && !current.isEmpty() && isPackageInstalled(current)) {
                return;
            }
            Settings.Secure.putString(getContentResolver(), "tts_default_synth", getPackageName());
            java.util.Locale locale = java.util.Locale.getDefault();
            Settings.Secure.putString(getContentResolver(), "tts_default_lang", locale.getISO3Language());
            Settings.Secure.putString(getContentResolver(), "tts_default_country", locale.getISO3Country());
            Settings.Secure.putString(getContentResolver(), "tts_default_variant", locale.getVariant());
            Log.i(TAG, "registered as default TTS engine (was '" + current + "')");
        } catch (Throwable t) {
            // Before the first unlock or without WRITE_SECURE_SETTINGS: harmless, the framework then
            // falls back to the highest-ranked engine on its own.
            Log.i(TAG, "default TTS engine check skipped: " + t.getClass().getSimpleName());
        }
    }

    private boolean isPackageInstalled(String pkg) {
        try {
            return getPackageManager().getPackageInfo(pkg, 0) != null;
        } catch (Throwable ignored) {
            return false;
        }
    }

    @Override
    protected String[] onGetLanguage() {
        final Locale locale = Locale.getDefault();
        return new String[]{
                safeIso3Language(locale),
                safeIso3Country(locale),
                locale.getVariant() == null ? "" : locale.getVariant()
        };
    }

    @Override
    protected int onIsLanguageAvailable(String lang, String country, String variant) {
        return availabilityOf(lang, country, variant);
    }

    @Override
    protected int onLoadLanguage(String lang, String country, String variant) {
        return availabilityOf(lang, country, variant);
    }

    @Override
    public String onGetDefaultVoiceNameFor(String lang, String country, String variant) {
        // 引擎不维护音色，宿主（Windows 侧）决定用哪个声音。
        return null;
    }

    @Override
    protected void onSynthesizeText(SynthesisRequest request, SynthesisCallback callback) {
        String text = "";
        try {
            CharSequence cs = request == null ? null : request.getCharSequenceText();
            if (cs != null) {
                text = cs.toString();
            } else if (request != null && request.getText() != null) {
                text = request.getText();
            }
        } catch (Throwable t) {
            Log.w(TAG, "read request failed", t);
        }

        if (text != null) {
            text = text.trim();
        }
        if (text == null || text.isEmpty()) {
            finishSilently(callback);
            return;
        }
        if (text.length() > MAX_TEXT_CHARS) {
            text = text.substring(0, MAX_TEXT_CHARS);
        }

        try {
            Intent intent = new Intent(ACTION_SAY);
            intent.setPackage(SYSTEMUI_PACKAGE);
            intent.addFlags(Intent.FLAG_RECEIVER_FOREGROUND);
            intent.putExtra(EXTRA_TEXT, text);
            intent.putExtra(EXTRA_LOCALE, localeTagOf(request));
            intent.putExtra(EXTRA_RATE, request == null ? 100 : request.getSpeechRate());
            intent.putExtra(EXTRA_PITCH, request == null ? 100 : request.getPitch());
            intent.putExtra(EXTRA_CALLER, request == null ? 0 : request.getCallerUid());
            sendBroadcast(intent);
            Log.i(TAG, "TTS_SAY len=" + text.length() + " locale=" + localeTagOf(request));
        } catch (Throwable t) {
            Log.w(TAG, "broadcast TTS_SAY failed", t);
        }

        // 客机侧不出声（宿主在说话），但要让 TTS 框架认为这条话语已经结束，
        // 否则 TalkBack 会一直等 onDone 而不推进队列。
        finishSilently(callback);
    }

    @Override
    protected void onStop() {
        try {
            Intent intent = new Intent(ACTION_STOP);
            intent.setPackage(SYSTEMUI_PACKAGE);
            intent.addFlags(Intent.FLAG_RECEIVER_FOREGROUND);
            sendBroadcast(intent);
            Log.i(TAG, "TTS_STOP");
        } catch (Throwable t) {
            Log.w(TAG, "broadcast TTS_STOP failed", t);
        }
    }

    // ---------------------------------------------------------------- helpers

    private static void finishSilently(SynthesisCallback callback) {
        if (callback == null) {
            return;
        }
        try {
            if (!callback.hasStarted()) {
                callback.start(16000, android.media.AudioFormat.ENCODING_PCM_16BIT, 1);
            }
            callback.done();
        } catch (Throwable t) {
            Log.w(TAG, "finish callback failed", t);
        }
    }

    private static String localeTagOf(SynthesisRequest request) {
        if (request == null) {
            return "";
        }
        String lang = request.getLanguage();
        if (lang == null || lang.isEmpty()) {
            return "";
        }
        String country = request.getCountry();
        String variant = request.getVariant();
        StringBuilder sb = new StringBuilder(lang);
        if (country != null && !country.isEmpty()) {
            sb.append('-').append(country.toUpperCase(Locale.ROOT));
        }
        if (variant != null && !variant.isEmpty()) {
            sb.append('-').append(variant);
        }
        return sb.toString();
    }

    private static int availabilityOf(String lang, String country, String variant) {
        if (lang == null || lang.isEmpty()) {
            return TextToSpeech.LANG_NOT_SUPPORTED;
        }
        // 本引擎对所有语言都「可用」：真正的语音由 Windows 侧决定。
        if (variant != null && !variant.isEmpty()) {
            return TextToSpeech.LANG_COUNTRY_VAR_AVAILABLE;
        }
        if (country != null && !country.isEmpty()) {
            return TextToSpeech.LANG_COUNTRY_AVAILABLE;
        }
        return TextToSpeech.LANG_AVAILABLE;
    }

    private static String safeIso3Language(Locale locale) {
        try {
            return locale.getISO3Language();
        } catch (Throwable ignored) {
            return locale.getLanguage();
        }
    }

    private static String safeIso3Country(Locale locale) {
        try {
            String c = locale.getISO3Country();
            return c == null ? "" : c;
        } catch (Throwable ignored) {
            return "";
        }
    }
}
