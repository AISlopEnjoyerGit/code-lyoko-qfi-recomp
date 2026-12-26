#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

#include <SDL3/SDL_audio.h>

class AudioBackend {
public:
    static AudioBackend& Instance();

    bool Init(uint32_t sampleRate, uint32_t channels);
    void Shutdown();

    // Wii AI DMA frames are big-endian and ordered right, left. SDL expects
    // native-endian interleaved left, right samples.
    bool PushWiiAiSamplesBE16(const uint8_t* data, size_t bytes);
    bool PushSamplesLE16(const int16_t* samples, size_t sampleCount);

    // Drops what is waiting to be heard, after a replay ran ahead.
    void Drain();
    // Milliseconds of silence heard since the start because nothing was ready.
    uint32_t MissingMs() const;

    // Applied to the final host output, covering both AX and direct AI DMA.
    void SetMasterVolume(float volume);
    void SetMuted(bool muted);
    // Mutes output without touching the user's persisted mute setting.
    void SetSilenced(bool silenced);

private:
    AudioBackend() = default;
    ~AudioBackend() = default;
    AudioBackend(const AudioBackend&) = delete;
    AudioBackend& operator=(const AudioBackend&) = delete;

    bool EnsureInitializedLocked(uint32_t sampleRate, uint32_t channels);
    bool QueueHasCapacityLocked(int incomingBytes);
    uint32_t QueueLimitBytesLocked() const;
    float EffectiveGainLocked() const;
    void ApplyGainLocked();

    mutable std::mutex m_mutex;
    SDL_AudioStream* m_stream = nullptr;
    SDL_AudioSpec m_spec{};
    uint32_t m_sampleRate = 0;
    uint32_t m_channels = 0;
    bool m_initialized = false;
    bool m_audioSubsystemReady = false;
    float m_masterVolume = 1.0f;
    bool m_muted = false;
    bool m_silenced = false;
    bool m_reportedDroppedBlock = false;
    // Written by the device thread each time it finds less than it needs
    static void SDLCALL OnDeviceRead(void* self, SDL_AudioStream* stream, int missing, int wanted);
    std::atomic<bool> m_dry{false};
    std::atomic<uint64_t> m_missingBytes{0};
    std::vector<int16_t> m_cushion;
    std::vector<int16_t> m_convertBuffer;
};
