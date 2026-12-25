#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>

#include <glm/vec3.hpp>

#include "Audio/AudioSettings.h"

namespace mukki
{

// miniaudio-backed audio engine. Public headers never expose backend types; the implementation
// lives in Audio/Backend/Miniaudio. The mixer runs on miniaudio's own thread, so the public API is
// intended to be called from the game thread and Update() once per frame.
class AudioEngine
{
public:
    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    [[nodiscard]] bool Init(const AudioSettings& settings = {});
    void Shutdown();
    [[nodiscard]] bool IsInitialized() const;

    [[nodiscard]] const AudioSettings& GetSettings() const;
    [[nodiscard]] std::uint32_t GetActiveVoiceCount() const;

    // Decodes a WAV/FLAC/MP3 file (or keeps the path for streamed playback). Returns an invalid
    // handle on failure.
    [[nodiscard]] AudioClipHandle LoadClip(const AudioClipDesc& desc);
    // Creates a clip from interleaved float PCM at the engine's sample rate/channels (procedural
    // effects, tests).
    [[nodiscard]] AudioClipHandle CreateClip(
        const AudioClipDesc& desc,
        std::span<const float> samples,
        std::uint32_t channels,
        std::uint32_t sampleRate);
    void ReleaseClip(AudioClipHandle clip);
    [[nodiscard]] bool IsClipValid(AudioClipHandle clip) const;

    [[nodiscard]] AudioVoiceHandle Play(const AudioVoiceDesc& desc);
    void Stop(AudioVoiceHandle voice, float fadeSeconds = 0.0f);
    void Pause(AudioVoiceHandle voice, bool paused);
    void StopAll(float fadeSeconds = 0.0f);
    [[nodiscard]] bool IsVoiceValid(AudioVoiceHandle voice) const;
    [[nodiscard]] bool IsVoicePlaying(AudioVoiceHandle voice) const;
    void SetVoiceTransform(
        AudioVoiceHandle voice,
        const glm::vec3& position,
        const glm::vec3& velocity);
    void SetVoiceVolumeDb(AudioVoiceHandle voice, float volumeDb);
    void SetVoicePitch(AudioVoiceHandle voice, float pitch);

    void SetListener(const AudioListener& listener);
    void SetGroupVolumeDb(AudioGroup group, float volumeDb);
    [[nodiscard]] float GetGroupVolumeDb(AudioGroup group) const;
    void SetGroupMuted(AudioGroup group, bool muted);
    [[nodiscard]] bool IsGroupMuted(AudioGroup group) const;

    // Advances fades and retires finished voices. Call once per frame.
    void Update(float deltaSeconds);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl{};
};

} // namespace mukki
