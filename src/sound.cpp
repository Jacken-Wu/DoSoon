#include <winrt/base.h>
#include "app.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmsystem.h>

namespace {
// Store a canonical PCM WAV so reminders never need to reopen or decode the original file.
struct WaveHeader {
    char riff[4] = {'R', 'I', 'F', 'F'};
    DWORD riffSize = 0;
    char format[8] = {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '};
    DWORD fmtSize = 16;
    WORD pcm = 1, channels = 0;
    DWORD rate = 0, bytesPerSecond = 0;
    WORD frameSize = 0, bits = 16;
    char data[4] = {'d', 'a', 't', 'a'};
    DWORD dataSize = 0;
};
static_assert(sizeof(WaveHeader) == 44);

struct MediaSession {
    MediaSession() { winrt::check_hresult(MFStartup(MF_VERSION)); }
    ~MediaSession() { MFShutdown(); }
};
struct Samples {
    winrt::com_ptr<IMFMediaBuffer> buffer;
    BYTE *bytes = nullptr;
    DWORD size = 0;
    explicit Samples(IMFSample *sample) {
        winrt::check_hresult(sample->ConvertToContiguousBuffer(buffer.put()));
        winrt::check_hresult(buffer->Lock(&bytes, nullptr, &size));
    }
    ~Samples() { buffer->Unlock(); }
};
DWORD embeddedSize() {
    return SizeofResource(instance, FindResourceW(instance, MAKEINTRESOURCEW(IDW_REMINDER), L"WAVE"));
}
// SND_ASYNC requires the data to stay alive even if the settings dialog closes.
TonePtr playing;
} // namespace

TonePtr importTone(const Text &path) {
    auto tone = std::make_shared<Tone>();
    std::filesystem::path file(path);
    tone->name = file.filename().wstring();
    MediaSession session;
    winrt::com_ptr<IMFByteStream> stream;
    winrt::check_hresult(MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST,
                                     MF_FILEFLAGS_NONE, path.c_str(), stream.put()));
    QWORD sourceBytes = 0;
    winrt::check_hresult(stream->GetLength(&sourceBytes));
    if (sourceBytes > maxToneFileBytes)
        throw ToneLimit::FileSize;
    tone->sourceBytes = Id(sourceBytes);
    winrt::com_ptr<IMFSourceReader> reader;
    winrt::check_hresult(MFCreateSourceReaderFromByteStream(stream.get(), nullptr, reader.put()));
    constexpr DWORD audio = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    winrt::check_hresult(reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE));
    winrt::check_hresult(reader->SetStreamSelection(audio, TRUE));
    winrt::com_ptr<IMFMediaType> requested, output;
    winrt::check_hresult(MFCreateMediaType(requested.put()));
    winrt::check_hresult(requested->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio));
    winrt::check_hresult(requested->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM));
    winrt::check_hresult(requested->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16));
    winrt::check_hresult(reader->SetCurrentMediaType(audio, nullptr, requested.get()));
    winrt::check_hresult(reader->GetCurrentMediaType(audio, output.put()));

    WaveHeader header;
    auto channels = MFGetAttributeUINT32(output.get(), MF_MT_AUDIO_NUM_CHANNELS, 0);
    header.rate = MFGetAttributeUINT32(output.get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
    if (channels < 1 || channels > 2 || !header.rate || header.rate > maxToneRate ||
        MFGetAttributeUINT32(output.get(), MF_MT_AUDIO_BITS_PER_SAMPLE, 0) != 16)
        throw std::runtime_error("unsupported audio format");
    header.channels = WORD(channels);
    header.frameSize = WORD(channels * 2);
    header.bytesPerSecond = header.rate * header.frameSize;
    const size_t limit = sizeof(header) + header.bytesPerSecond * maxToneSeconds;
    auto &wav = tone->wav;
    wav.resize(sizeof(header));
    for (;;) {
        DWORD flags = 0;
        winrt::com_ptr<IMFSample> sample;
        winrt::check_hresult(reader->ReadSample(audio, 0, nullptr, &flags, nullptr, sample.put()));
        if (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED))
            throw std::runtime_error("audio stream changed");
        if (sample) {
            Samples data(sample.get());
            // Reject the first frame beyond the limit, even if the displayed milliseconds round down.
            if (data.size > limit - wav.size())
                throw ToneLimit::Duration;
            if (data.size)
                wav.insert(wav.end(), data.bytes, data.bytes + data.size);
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
            break;
    }
    header.dataSize = DWORD(wav.size() - sizeof(header));
    header.riffSize = DWORD(wav.size() - 8);
    memcpy(wav.data(), &header, sizeof(header));
    if (!toneDuration(tone))
        throw std::runtime_error("empty audio");
    return tone;
}

// Duration is the actual decoded frame count, including the tail of the chime.
unsigned toneDuration(const TonePtr &tone) {
    if (tone && (tone->sourceBytes <= 0 || tone->sourceBytes > maxToneFileBytes))
        return 0;
    WaveHeader h;
    size_t size = tone ? tone->wav.size() : embeddedSize();
    if (size <= sizeof(h) || size > maxWaveBytes)
        return 0;
    const void *data = nullptr;
    if (tone)
        data = tone->wav.data();
    else {
        auto res = FindResourceW(instance, MAKEINTRESOURCEW(IDW_REMINDER), L"WAVE");
        data = LockResource(LoadResource(instance, res));
    }
    if (!data)
        return 0;
    memcpy(&h, data, sizeof(h));
    if (h.dataSize != size - sizeof(h))
        return 0;
    if (memcmp(h.riff, "RIFF", 4) || memcmp(h.format, "WAVEfmt ", 8) || memcmp(h.data, "data", 4) ||
        h.riffSize != h.dataSize + 36 || h.fmtSize != 16 || h.pcm != 1 || h.bits != 16 ||
        h.channels < 1 || h.channels > 2 || !h.rate || h.rate > maxToneRate || h.frameSize != h.channels * 2 ||
        h.bytesPerSecond != h.frameSize * h.rate || h.dataSize % h.frameSize ||
        h.dataSize > h.bytesPerSecond * maxToneSeconds)
        return 0;
    return unsigned((1000ULL * h.dataSize + h.bytesPerSecond / 2) / h.bytesPerSecond);
}

Text toneLimits() {
    return L"最长 " + num(maxToneSeconds) + L" 秒，最大 " + num(maxToneFileBytes / 1024) + L" KiB";
}
Text toneDetails(const TonePtr &tone) {
    auto bytes = tone ? tone->sourceBytes : embeddedSize();
    wchar_t text[128]{};
    swprintf_s(text, L"时长 %.3f 秒  ·  大小 %.2f KiB", toneDuration(tone) / 1000., bytes / 1024.);
    return Text(text) + L"    " + toneLimits();
}

void stopReminder() {
    PlaySoundW(nullptr, nullptr, 0);
    playing.reset();
}
void playCompletion() {
    PlaySoundW(MAKEINTRESOURCEW(IDW_COMPLETE), instance, SND_RESOURCE | SND_ASYNC | SND_NODEFAULT);
}
bool playReminder(const TonePtr &tone) {
    stopReminder();
    if (tone && toneDuration(tone)) {
        if (PlaySoundW(reinterpret_cast<LPCWSTR>(tone->wav.data()), nullptr,
                       SND_MEMORY | SND_ASYNC | SND_NODEFAULT)) {
            playing = tone;
            return true;
        }
        return false;
    }
    return PlaySoundW(MAKEINTRESOURCEW(IDW_REMINDER), instance, SND_RESOURCE | SND_ASYNC | SND_NODEFAULT);
}
