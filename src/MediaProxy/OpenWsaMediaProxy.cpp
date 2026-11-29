#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wincrypt.h>
#include <wincodec.h>

#include <winrt/base.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Media.Core.h>
#include <winrt/Windows.Media.Playback.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "runtimeobject.lib")
#pragma comment(lib, "windowsapp.lib")

namespace {

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::mutex g_stdoutMutex;
void WriteParentLine(const std::string& line) noexcept {
    std::lock_guard lock(g_stdoutMutex);
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!hOut || hOut == INVALID_HANDLE_VALUE) {
        return;
    }
    const std::string payload = line + "\n";
    DWORD written = 0;
    WriteFile(hOut, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
}

template <typename AsyncOp>
auto AwaitWinrtPump(AsyncOp const& op) {
    while (op.Status() == winrt::Windows::Foundation::AsyncStatus::Started) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(4);
    }
    return op.GetResults();
}

winrt::Windows::Storage::Streams::InMemoryRandomAccessStream BytesToStream(const std::vector<uint8_t>& bytes) {
    using namespace winrt::Windows::Storage::Streams;
    InMemoryRandomAccessStream stream;
    DataWriter writer(stream.GetOutputStreamAt(0));
    writer.WriteBytes(bytes);
    AwaitWinrtPump(writer.StoreAsync());
    AwaitWinrtPump(writer.FlushAsync());
    writer.DetachStream();
    stream.Seek(0);
    return stream;
}

winrt::Windows::Storage::Streams::InMemoryRandomAccessStream BuildSilentWavStream() {
    constexpr uint32_t kSampleRate = 44100;
    constexpr uint16_t kChannels = 2;
    constexpr uint16_t kBits = 16;
    constexpr uint16_t kBlockAlign = kChannels * (kBits / 8);
    constexpr uint32_t kDataLen = kSampleRate * kBlockAlign * 2;
    std::vector<uint8_t> wav(44 + kDataLen, 0);
    auto putU32 = [&](size_t off, uint32_t v) { std::memcpy(wav.data() + off, &v, 4); };
    auto putU16 = [&](size_t off, uint16_t v) { std::memcpy(wav.data() + off, &v, 2); };
    std::memcpy(wav.data() + 0, "RIFF", 4);
    putU32(4, 36 + kDataLen);
    std::memcpy(wav.data() + 8, "WAVEfmt ", 8);
    putU32(16, 16);
    putU16(20, 1);
    putU16(22, kChannels);
    putU32(24, kSampleRate);
    putU32(28, kSampleRate * kBlockAlign);
    putU16(32, kBlockAlign);
    putU16(34, kBits);
    std::memcpy(wav.data() + 36, "data", 4);
    putU32(40, kDataLen);

    // 1-LSB AC dither (-90.3 dB, zero DC offset, completely inaudible)
    constexpr int16_t kDither[4] = {1, 0, -1, 0};
    for (size_t frame = 0; 44 + frame * 4 + 4 <= wav.size(); ++frame) {
        const int16_t sample = kDither[frame & 3u];
        std::memcpy(wav.data() + 44 + frame * 4, &sample, 2);
        std::memcpy(wav.data() + 44 + frame * 4 + 2, &sample, 2);
    }
    return BytesToStream(wav);
}

bool DecodeBase64(const std::string& b64, std::vector<uint8_t>& out) noexcept {
    if (b64.empty()) {
        return false;
    }
    DWORD outLen = 0;
    if (!CryptStringToBinaryA(
            b64.c_str(), static_cast<DWORD>(b64.size()), CRYPT_STRING_BASE64, nullptr, &outLen, nullptr, nullptr) ||
        outLen == 0 || outLen > 2u * 1024u * 1024u) {
        return false;
    }
    out.resize(outLen);
    if (!CryptStringToBinaryA(
            b64.c_str(), static_cast<DWORD>(b64.size()), CRYPT_STRING_BASE64, out.data(), &outLen, nullptr, nullptr)) {
        out.clear();
        return false;
    }
    out.resize(outLen);
    return true;
}

bool EncodeIcoFileToPngBytes(const std::wstring& icoPath, std::vector<uint8_t>& outPng) noexcept {
    if (icoPath.empty() || GetFileAttributesW(icoPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    winrt::com_ptr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.put()))) || !factory) {
        return false;
    }
    winrt::com_ptr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(icoPath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, decoder.put())) || !decoder) {
        return false;
    }
    UINT frameCount = 0;
    if (FAILED(decoder->GetFrameCount(&frameCount)) || frameCount == 0) {
        return false;
    }
    // Pick the largest icon frame available in the .ico file for crisp thumbnail quality
    UINT bestIdx = 0;
    UINT bestArea = 0;
    for (UINT i = 0; i < frameCount; ++i) {
        winrt::com_ptr<IWICBitmapFrameDecode> f;
        UINT w = 0, h = 0;
        if (SUCCEEDED(decoder->GetFrame(i, f.put())) && f && SUCCEEDED(f->GetSize(&w, &h))) {
            if (w * h >= bestArea) {
                bestArea = w * h;
                bestIdx = i;
            }
        }
    }
    winrt::com_ptr<IWICBitmapFrameDecode> bestFrame;
    if (FAILED(decoder->GetFrame(bestIdx, bestFrame.put())) || !bestFrame) {
        return false;
    }
    winrt::com_ptr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(converter.put())) || !converter) {
        return false;
    }
    if (FAILED(converter->Initialize(bestFrame.get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeMedianCut))) {
        return false;
    }
    winrt::com_ptr<IStream> memStream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, memStream.put())) || !memStream) {
        return false;
    }
    winrt::com_ptr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.put())) || !encoder) {
        return false;
    }
    if (FAILED(encoder->Initialize(memStream.get(), WICBitmapEncoderNoCache))) {
        return false;
    }
    winrt::com_ptr<IWICBitmapFrameEncode> outFrame;
    if (FAILED(encoder->CreateNewFrame(outFrame.put(), nullptr)) || !outFrame) {
        return false;
    }
    if (FAILED(outFrame->Initialize(nullptr)) ||
        FAILED(outFrame->WriteSource(converter.get(), nullptr)) ||
        FAILED(outFrame->Commit()) ||
        FAILED(encoder->Commit())) {
        return false;
    }
    HGLOBAL hGlobal = nullptr;
    if (FAILED(GetHGlobalFromStream(memStream.get(), &hGlobal)) || !hGlobal) {
        return false;
    }
    const SIZE_T sz = GlobalSize(hGlobal);
    if (sz == 0 || sz > 2u * 1024u * 1024u) {
        return false;
    }
    void* ptr = GlobalLock(hGlobal);
    if (!ptr) {
        return false;
    }
    outPng.assign(static_cast<const uint8_t*>(ptr), static_cast<const uint8_t*>(ptr) + sz);
    GlobalUnlock(hGlobal);
    return !outPng.empty();
}

std::wstring ParseAumidArg() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring aumid;
    if (argv) {
        for (int i = 1; i + 1 < argc; ++i) {
            if (_wcsicmp(argv[i], L"--aumid") == 0) {
                aumid = argv[i + 1];
                break;
            }
        }
        LocalFree(argv);
    }
    return aumid;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    const std::wstring aumid = ParseAumidArg();
    if (!aumid.empty()) {
        SetCurrentProcessExplicitAppUserModelID(aumid.c_str());
    }

    winrt::init_apartment(winrt::apartment_type::single_threaded);

    using namespace winrt::Windows::Data::Json;
    using namespace winrt::Windows::Media;
    using namespace winrt::Windows::Media::Core;
    using namespace winrt::Windows::Media::Playback;
    using namespace winrt::Windows::Storage::Streams;

    InMemoryRandomAccessStream anchorStream{nullptr};
    MediaSource anchorSource{nullptr};
    MediaPlaybackItem playbackItem{nullptr};
    MediaPlayer player{nullptr};
    SystemMediaTransportControls smtc{nullptr};
    winrt::event_token btnToken{};

    try {
        anchorStream = BuildSilentWavStream();
        anchorSource = MediaSource::CreateFromStream(anchorStream, L"audio/wav");
        playbackItem = MediaPlaybackItem(anchorSource);

        player = MediaPlayer();
        player.AudioCategory(MediaPlayerAudioCategory::Media);
        player.CommandManager().IsEnabled(false);
        player.Volume(1.0);
        player.IsLoopingEnabled(true);
        player.Source(playbackItem);

        smtc = player.SystemMediaTransportControls();
        smtc.IsEnabled(false);
        smtc.IsPlayEnabled(true);
        smtc.IsPauseEnabled(true);
        smtc.IsNextEnabled(false);
        smtc.IsPreviousEnabled(false);
        smtc.IsStopEnabled(true);
        btnToken = smtc.ButtonPressed(
            [](SystemMediaTransportControls const&, SystemMediaTransportControlsButtonPressedEventArgs const& args) {
                switch (args.Button()) {
                case SystemMediaTransportControlsButton::Play: WriteParentLine("CMD play"); break;
                case SystemMediaTransportControlsButton::Pause: WriteParentLine("CMD pause"); break;
                case SystemMediaTransportControlsButton::Next: WriteParentLine("CMD next"); break;
                case SystemMediaTransportControlsButton::Previous: WriteParentLine("CMD prev"); break;
                case SystemMediaTransportControlsButton::Stop: WriteParentLine("CMD stop"); break;
                default: break;
                }
            });
        WriteParentLine("LOG ready aumid=" + WideToUtf8(aumid));
    } catch (const winrt::hresult_error& e) {
        WriteParentLine("LOG init_failed hr=" + std::to_string(static_cast<long>(e.code().value)));
        winrt::uninit_apartment();
        return 1;
    } catch (...) {
        winrt::uninit_apartment();
        return 1;
    }

    std::mutex qMutex;
    std::deque<std::string> cmdQueue;
    std::atomic<bool> quitFlag{false};
    HANDLE wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    std::thread stdinThread([&]() {
        HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
        if (!hIn || hIn == INVALID_HANDLE_VALUE) {
            quitFlag.store(true, std::memory_order_release);
            SetEvent(wakeEvent);
            return;
        }
        std::string buf;
        char chunk[4096];
        DWORD bytesRead = 0;
        while (ReadFile(hIn, chunk, sizeof(chunk), &bytesRead, nullptr) && bytesRead > 0) {
            buf.append(chunk, bytesRead);
            size_t nl = 0;
            bool pushed = false;
            while ((nl = buf.find('\n')) != std::string::npos) {
                std::string line = buf.substr(0, nl);
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                buf.erase(0, nl + 1);
                if (!line.empty()) {
                    std::lock_guard lock(qMutex);
                    cmdQueue.push_back(std::move(line));
                    pushed = true;
                }
            }
            if (pushed) {
                SetEvent(wakeEvent);
            }
        }
        quitFlag.store(true, std::memory_order_release);
        SetEvent(wakeEvent);
    });

    bool anchorPlaying = false;
    bool loggedFirstSessionCheck = false;
    std::wstring cachedArtHash;
    InMemoryRandomAccessStream cachedArtStream{nullptr};
    std::wstring cachedIconPath;
    InMemoryRandomAccessStream cachedIconStream{nullptr};

    while (true) {
        const DWORD rc = MsgWaitForMultipleObjects(1, &wakeEvent, FALSE, INFINITE, QS_ALLINPUT);
        if (rc == WAIT_OBJECT_0 + 1) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            continue;
        }

        std::deque<std::string> batch;
        {
            std::lock_guard lock(qMutex);
            batch.swap(cmdQueue);
        }

        bool shouldExit = quitFlag.load(std::memory_order_acquire);
        for (const auto& line : batch) {
            if (line == "QUIT") {
                shouldExit = true;
                break;
            }
            if (line == "CLEAR") {
                try {
                    if (anchorPlaying) {
                        player.Pause();
                        anchorPlaying = false;
                    }
                    smtc.PlaybackStatus(MediaPlaybackStatus::Stopped);
                    smtc.IsEnabled(false);
                } catch (...) {
                }
                continue;
            }
            if (line.rfind("UPDATE ", 0) == 0) {
                try {
                    JsonObject obj = JsonObject::Parse(Utf8ToWide(line.substr(7)));
                    const std::wstring pkg(obj.GetNamedString(L"pkg", L"").c_str());
                    const std::wstring title(obj.GetNamedString(L"title", L"").c_str());
                    const std::wstring artist(obj.GetNamedString(L"artist", L"").c_str());
                    const std::wstring album(obj.GetNamedString(L"album", L"").c_str());
                    const bool playing = obj.GetNamedBoolean(L"playing", false);
                    const bool canNext = obj.GetNamedBoolean(L"canNext", false);
                    const bool canPrev = obj.GetNamedBoolean(L"canPrev", false);
                    const bool canPlay = obj.GetNamedBoolean(L"canPlay", true);
                    const bool canPause = obj.GetNamedBoolean(L"canPause", true);
                    const bool canStop = obj.GetNamedBoolean(L"canStop", true);
                    const int64_t posMs = static_cast<int64_t>(obj.GetNamedNumber(L"posMs", 0.0));
                    const int64_t durMs = static_cast<int64_t>(obj.GetNamedNumber(L"durMs", 0.0));
                    const std::wstring artHash(obj.GetNamedString(L"artHash", L"").c_str());
                    const std::wstring artB64W(obj.GetNamedString(L"artB64", L"").c_str());
                    const std::wstring iconPath(obj.GetNamedString(L"iconPath", L"").c_str());

                    if (pkg.empty() && title.empty()) {
                        if (anchorPlaying) {
                            player.Pause();
                            anchorPlaying = false;
                        }
                        smtc.PlaybackStatus(MediaPlaybackStatus::Stopped);
                        smtc.IsEnabled(false);
                        continue;
                    }

                    if (playing) {
                        if (!anchorPlaying) {
                            player.Play();
                            anchorPlaying = true;
                        }
                    } else if (anchorPlaying) {
                        player.Pause();
                        anchorPlaying = false;
                    }

                    smtc.IsPlayEnabled(canPlay);
                    smtc.IsPauseEnabled(canPause);
                    smtc.IsNextEnabled(canNext);
                    smtc.IsPreviousEnabled(canPrev);
                    smtc.IsStopEnabled(canStop);
                    smtc.IsEnabled(true);
                    smtc.PlaybackStatus(playing ? MediaPlaybackStatus::Playing : MediaPlaybackStatus::Paused);

                    const std::wstring dispTitle = title.empty() ? pkg : title;
                    const std::wstring dispArtist = artist.empty() ? L"OpenWsa Android" : artist;

                    auto updater = smtc.DisplayUpdater();
                    updater.Type(MediaPlaybackType::Music);
                    auto props = updater.MusicProperties();
                    props.Title(dispTitle);
                    props.Artist(dispArtist);
                    props.AlbumTitle(album);

                    // Update real cover artwork (JPEG from Android MediaMetadata) or fall back to app icon PNG!
                    InMemoryRandomAccessStream thumbStream{nullptr};
                    if (!artB64W.empty()) {
                        std::vector<uint8_t> jpegBytes;
                        if (DecodeBase64(WideToUtf8(artB64W), jpegBytes)) {
                            cachedArtStream = BytesToStream(jpegBytes);
                            cachedArtHash = artHash;
                            thumbStream = cachedArtStream;
                        }
                    } else if (!artHash.empty() && artHash == cachedArtHash && cachedArtStream) {
                        thumbStream = cachedArtStream;
                    } else if (artHash.empty()) {
                        cachedArtHash.clear();
                        cachedArtStream = nullptr;
                        if (!iconPath.empty()) {
                            if (iconPath != cachedIconPath || !cachedIconStream) {
                                std::vector<uint8_t> pngBytes;
                                if (EncodeIcoFileToPngBytes(iconPath, pngBytes)) {
                                    cachedIconStream = BytesToStream(pngBytes);
                                    cachedIconPath = iconPath;
                                }
                            }
                            thumbStream = cachedIconStream;
                        }
                    }
                    if (thumbStream) {
                        thumbStream.Seek(0);
                        updater.Thumbnail(RandomAccessStreamReference::CreateFromStream(thumbStream));
                    }
                    updater.Update();

                    if (durMs > 0) {
                        SystemMediaTransportControlsTimelineProperties timeline;
                        timeline.StartTime(std::chrono::milliseconds(0));
                        timeline.MinSeekTime(std::chrono::milliseconds(0));
                        timeline.EndTime(std::chrono::milliseconds(durMs));
                        timeline.MaxSeekTime(std::chrono::milliseconds(durMs));
                        timeline.Position(std::chrono::milliseconds((std::clamp)(posMs, int64_t{0}, durMs)));
                        smtc.UpdateTimelineProperties(timeline);
                    }

                    if (playing && !loggedFirstSessionCheck) {
                        loggedFirstSessionCheck = true;
                        try {
                            using namespace winrt::Windows::Media::Control;
                            Sleep(250);
                            auto mgr = AwaitWinrtPump(GlobalSystemMediaTransportControlsSessionManager::RequestAsync());
                            if (mgr) {
                                auto sessions = mgr.GetSessions();
                                auto cur = mgr.GetCurrentSession();
                                const std::string curId = cur ? WideToUtf8(std::wstring(cur.SourceAppUserModelId().c_str())) : "NONE";
                                WriteParentLine("LOG session_check count=" + std::to_string(sessions.Size()) + " cur=" + curId);
                            }
                        } catch (...) {
                        }
                    }
                } catch (...) {
                }
            }
        }

        if (shouldExit) {
            break;
        }
    }

    try {
        if (smtc) {
            smtc.ButtonPressed(btnToken);
            smtc.IsEnabled(false);
        }
        if (player) {
            player.Pause();
            player.Close();
        }
    } catch (...) {
    }

    if (stdinThread.joinable()) {
        stdinThread.detach();
    }
    CloseHandle(wakeEvent);
    winrt::uninit_apartment();
    return 0;
}
