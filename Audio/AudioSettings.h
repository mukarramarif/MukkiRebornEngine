#pragma once

#include <cmath>
#include <cstdint>
#include <filesystem>

#include <glm/vec3.hpp>

namespace mukki
{

// Mixer buses. Master is applied by the engine endpoint; the others are sound groups.
enum class AudioGroup : std::uint8_t
{
    Master = 0,
    Sfx,
    Music,
    Ambient,
    Count,
};

enum class AudioBackend : std::uint8_t
{
    Auto = 0, // platform default (WASAPI / CoreAudio / ALSA / PulseAudio)
    Null,     // headless mixing, used by tests and MRE_AUDIO_OFF
};

using AudioClipHandle = std::uint32_t;
using AudioVoiceHandle = std::uint32_t;

inline constexpr AudioClipHandle kInvalidAudioClip = 0u;
inline constexpr AudioVoiceHandle kInvalidAudioVoice = 0u;
inline constexpr std::uint32_t kAudioGroupCount = static_cast<std::uint32_t>(AudioGroup::Count);

[[nodiscard]] inline float LinearToDecibels(float linear)
{
    return linear > 1.0e-6f ? 20.0f * std::log10(linear) : -144.0f;
}

[[nodiscard]] inline float DecibelsToLinear(float decibels)
{
    return decibels <= -144.0f ? 0.0f : std::pow(10.0f, decibels / 20.0f);
}

struct AudioSettings
{
    AudioBackend backend = AudioBackend::Auto;
    std::uint32_t sampleRate = 48000;
    std::uint32_t channels = 2;
    std::uint32_t maxVoices = 64;
    float masterVolumeDb = 0.0f;
    bool spatialAudio = true;
};

struct AudioListener
{
    glm::vec3 position{0.0f};
    glm::vec3 forward{0.0f, 0.0f, -1.0f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    glm::vec3 velocity{0.0f}; // metres/second, approximate doppler
};

struct AudioClipDesc
{
    std::filesystem::path path{}; // WAV / FLAC / MP3
    bool stream = false;          // music/ambience: decode while playing
    bool loop = false;
    AudioGroup group = AudioGroup::Sfx;
};

struct AudioVoiceDesc
{
    AudioClipHandle clip = kInvalidAudioClip;
    AudioGroup group = AudioGroup::Sfx;
    bool spatialized = true;
    bool loop = false;
    float volumeDb = 0.0f;
    float pitch = 1.0f;
    float minDistanceMeters = 1.0f;
    float maxDistanceMeters = 250.0f;
    float rolloff = 1.0f;
    glm::vec3 position{0.0f};
    glm::vec3 velocity{0.0f};
};

} // namespace mukki
