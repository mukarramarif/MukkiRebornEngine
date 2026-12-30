#include "Runtime/GameAudioHost.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <vector>

#include "Audio/AudioEngine.h"

namespace mukki
{

namespace
{

// Deterministic one-second filtered-noise + turbine loop used when a game requests an engine loop
// and no authored clip file is present.
std::vector<float> BuildFallbackEngineLoop(std::uint32_t sampleRate, std::uint32_t channels)
{
    std::vector<float> samples(static_cast<std::size_t>(sampleRate) * channels);
    std::uint32_t state = 0x12345678u;
    float brown = 0.0f;
    for (std::uint32_t frame = 0; frame < sampleRate; ++frame)
    {
        state = state * 1664525u + 1013904223u;
        const float white = (static_cast<float>(state & 0xFFFFFFu) / 8388608.0f) - 1.0f;
        brown = std::clamp(brown * 0.992f + white * 0.045f, -1.0f, 1.0f);

        const float phase = static_cast<float>(frame) / static_cast<float>(sampleRate);
        const float turbine = 0.35f * std::sin(phase * 6.2831853f * 55.0f) +
                              0.20f * std::sin(phase * 6.2831853f * 108.0f);
        const float value = brown * 0.6f + turbine * 0.4f;
        for (std::uint32_t channel = 0; channel < channels; ++channel)
        {
            samples[static_cast<std::size_t>(frame) * channels + channel] = value * 0.5f;
        }
    }
    return samples;
}

} // namespace

void GameAudioHost::Shutdown(AudioEngine& audio)
{
    if (m_voice != kInvalidAudioVoice)
    {
        audio.Stop(m_voice, 0.0f);
        m_voice = kInvalidAudioVoice;
    }
    ReleaseClip(audio);
    m_running = false;
}

void GameAudioHost::ReleaseClip(AudioEngine& audio)
{
    if (m_clip != kInvalidAudioClip)
    {
        audio.ReleaseClip(m_clip);
        m_clip = kInvalidAudioClip;
    }
    m_clipPath.clear();
}

void GameAudioHost::EnsureClip(AudioEngine& audio, const GameAudioLoop& loop)
{
    if (m_clip != kInvalidAudioClip && m_clipPath == loop.clipPath)
    {
        return;
    }
    ReleaseClip(audio);
    m_clipPath = loop.clipPath;

    const AudioSettings settings = audio.GetSettings();
    AudioClipDesc desc{};
    desc.group = AudioGroup::Sfx;
    desc.loop = loop.loop;

    if (!loop.clipPath.empty())
    {
        const std::filesystem::path path{loop.clipPath};
        std::error_code error{};
        if (std::filesystem::exists(path, error))
        {
            desc.path = path;
            m_clip = audio.LoadClip(desc);
        }
    }
    if (m_clip == kInvalidAudioClip && loop.proceduralFallback)
    {
        const std::vector<float> samples = BuildFallbackEngineLoop(settings.sampleRate, settings.channels);
        desc.path.clear();
        m_clip = audio.CreateClip(desc, samples, settings.channels, settings.sampleRate);
        m_loop = true;
    }
    else
    {
        m_loop = loop.loop;
    }
}

void GameAudioHost::Update(AudioEngine& audio, const GameAudioLoop& loop)
{
    if (!audio.IsInitialized())
    {
        return;
    }

    if (!loop.active)
    {
        if (m_voice != kInvalidAudioVoice)
        {
            audio.Stop(m_voice, 0.25f);
            m_voice = kInvalidAudioVoice;
        }
        m_running = false;
        return;
    }

    EnsureClip(audio, loop);
    if (m_clip == kInvalidAudioClip)
    {
        return;
    }

    const float throttle = std::clamp(loop.throttle, 0.0f, 1.0f);
    if (m_voice == kInvalidAudioVoice)
    {
        AudioVoiceDesc desc{};
        desc.clip = m_clip;
        desc.group = AudioGroup::Sfx;
        desc.spatialized = true;
        desc.loop = m_loop;
        desc.volumeDb = m_loop ? -26.0f : loop.volumeDb;
        desc.pitch = m_loop ? 0.6f : 1.0f;
        desc.minDistanceMeters = loop.minDistanceMeters;
        desc.maxDistanceMeters = loop.maxDistanceMeters;
        desc.position = loop.position;
        m_voice = audio.Play(desc);
        m_running = m_voice != kInvalidAudioVoice;
    }

    if (m_voice != kInvalidAudioVoice)
    {
        audio.SetVoiceTransform(m_voice, loop.position, loop.velocity);
        if (m_loop)
        {
            audio.SetVoiceVolumeDb(m_voice, -26.0f + throttle * 26.0f);
            audio.SetVoicePitch(m_voice, 0.6f + throttle * 0.9f);
        }
    }
}

} // namespace mukki
