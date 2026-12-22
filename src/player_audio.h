#pragma once
// Audio output for the player.

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>
#include <wrl/client.h>
#include <xaudio2.h>

namespace player {

class AudioOutput {
public:
    using Samples = std::shared_ptr<const std::vector<int16_t>>;

    ~AudioOutput() {
        stop();
        if (m_master) m_master->DestroyVoice();
    }
    bool playing() const { return m_voice != nullptr; }

    bool start(Samples samples, int rate, int channels, double seconds, float volume) {
        stop();
        if (!samples || !initialize(rate)) return false;
        const uint64_t total = samples->size() / channels;
        const uint64_t first = (uint64_t)(seconds * rate);
        const uint64_t limit = XAUDIO2_MAX_BUFFER_BYTES / (2ull * channels);
        if (first + 256 >= total) return false;
        WAVEFORMATEX format{};
        format.wFormatTag = WAVE_FORMAT_PCM;
        format.nChannels = (WORD)channels;
        format.nSamplesPerSec = (DWORD)rate;
        format.wBitsPerSample = 16;
        format.nBlockAlign = (WORD)(channels * 2);
        format.nAvgBytesPerSec = format.nBlockAlign * format.nSamplesPerSec;
        if (FAILED(m_engine->CreateSourceVoice(&m_voice, &format))) { m_voice = nullptr; return false; }
        XAUDIO2_BUFFER buffer{};
        buffer.Flags = XAUDIO2_END_OF_STREAM;
        buffer.AudioBytes = (UINT32)(std::min(total - first, limit) * format.nBlockAlign);
        buffer.pAudioData = reinterpret_cast<const BYTE*>(samples->data() + first * channels);
        m_voice->SetVolume(volume);
        if (FAILED(m_voice->SubmitSourceBuffer(&buffer)) || FAILED(m_voice->Start())) { stop(); return false; }
        m_samples = std::move(samples);
        m_start = seconds;
        m_rate = rate;
        return true;
    }
    void stop() {
        if (m_voice) m_voice->DestroyVoice();
        m_voice = nullptr;
        m_samples.reset();
    }
    void setVolume(float volume) { if (m_voice) m_voice->SetVolume(volume); }

    // Position of the sound that is audible now. False once everything was played.
    bool position(double& seconds) const {
        if (!m_voice) return false;
        XAUDIO2_VOICE_STATE state{};
        m_voice->GetState(&state);
        if (state.BuffersQueued == 0) return false;
        XAUDIO2_PERFORMANCE_DATA performance{};
        m_engine->GetPerformanceData(&performance);
        const double latency = std::min(0.5, performance.CurrentLatencyInSamples / (double)m_deviceRate);
        seconds = m_start + (double)state.SamplesPlayed / m_rate - latency;
        return state.SamplesPlayed > 0;
    }

private:
    // The output runs at the rate of the clip, Windows converts it for the device.
    bool initialize(int rate) {
        if (m_master && m_requestedRate == rate) return true;
        if (m_failed) return false;
        if (m_master) m_master->DestroyVoice();
        m_master = nullptr;
        m_failed = (!m_engine && FAILED(XAudio2Create(&m_engine))) || FAILED(m_engine->CreateMasteringVoice(&m_master, XAUDIO2_DEFAULT_CHANNELS, rate));
        if (m_failed) { m_master = nullptr; return false; }
        XAUDIO2_VOICE_DETAILS details{};
        m_master->GetVoiceDetails(&details);
        m_requestedRate = rate;
        m_deviceRate = std::max(1, (int)details.InputSampleRate);
        return true;
    }
    Microsoft::WRL::ComPtr<IXAudio2> m_engine;
    IXAudio2MasteringVoice* m_master = nullptr;
    IXAudio2SourceVoice* m_voice = nullptr;
    Samples m_samples;
    double m_start = 0;
    int m_rate = 48000, m_deviceRate = 48000, m_requestedRate = 0;
    bool m_failed = false;
};

} // namespace player
