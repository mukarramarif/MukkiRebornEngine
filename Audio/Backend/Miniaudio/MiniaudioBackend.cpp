#include "Audio/AudioEngine.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <miniaudio.h>

#include <glm/geometric.hpp>

#include "Utilities/Log.h"
#include "Utilities/PathUtils.h"

namespace mukki
{
namespace
{

constexpr float kSpeedOfSoundMps = 343.0f;

[[nodiscard]] std::uint32_t GroupIndex(AudioGroup group)
{
    const auto value = static_cast<std::uint32_t>(group);
    return value < kAudioGroupCount ? value : static_cast<std::uint32_t>(AudioGroup::Sfx);
}

[[nodiscard]] AudioSettings SanitizeSettings(AudioSettings settings)
{
    settings.sampleRate = std::clamp(settings.sampleRate, 8000u, 192000u);
    settings.channels = std::clamp(settings.channels, 1u, 2u);
    settings.maxVoices = std::clamp(settings.maxVoices, 1u, 256u);
    if (!std::isfinite(settings.masterVolumeDb))
    {
        settings.masterVolumeDb = 0.0f;
    }
    return settings;
}

[[nodiscard]] glm::vec3 SafeDirection(const glm::vec3& value, const glm::vec3& fallback)
{
    const float lengthSquared = glm::dot(value, value);
    if (!std::isfinite(lengthSquared) || lengthSquared < 1.0e-12f)
    {
        return fallback;
    }
    return value / std::sqrt(lengthSquared);
}

[[nodiscard]] AudioListener SanitizeListener(const AudioListener& listener)
{
    AudioListener result = listener;
    result.forward = SafeDirection(listener.forward, glm::vec3(0.0f, 0.0f, -1.0f));
    glm::vec3 up = SafeDirection(listener.up, glm::vec3(0.0f, 1.0f, 0.0f));
    // Orthogonalize the up vector against the forward axis so miniaudio gets a stable basis.
    up -= result.forward * glm::dot(up, result.forward);
    result.up = SafeDirection(up, glm::vec3(0.0f, 1.0f, 0.0f));
    return result;
}

} // namespace

struct AudioEngine::Impl
{
    struct Clip
    {
        bool streaming = false;
        std::filesystem::path path{};
        std::vector<float> samples{};
        std::uint32_t channels = 2;
        std::uint32_t sampleRate = 48000;
        bool loop = false;
    };

    struct Voice
    {
        AudioClipHandle clip = kInvalidAudioClip;
        AudioGroup group = AudioGroup::Sfx;

        ma_sound sound{};
        ma_audio_buffer buffer{};
        bool soundInitialized = false;
        bool bufferInitialized = false;

        bool spatialized = false;
        bool looping = false;
        bool paused = false;

        float baseVolumeDb = 0.0f;
        float basePitch = 1.0f;

        glm::vec3 position{0.0f};
        glm::vec3 velocity{0.0f};
        float minDistance = 1.0f;
        float maxDistance = 250.0f;
        float rolloff = 1.0f;

        bool fading = false;
        bool stopAfterFade = false;
        float fadeElapsed = 0.0f;
        float fadeDuration = 0.0f;
        float fadeFrom = 1.0f;
        float fadeTo = 1.0f;
        float fadeCurrent = 1.0f;
    };

    AudioSettings settings{};
    bool initialized = false;

    ma_engine engine{};
    bool engineInitialized = false;
    // The null backend drives a real miniaudio null device (via a null-backend context) so sounds
    // still start and finish in headless builds/tests; `noDevice` would skip the mixer entirely.
    ma_context nullContext{};
    bool nullContextInitialized = false;
    ma_sound_group groups[kAudioGroupCount]{};
    bool groupInitialized[kAudioGroupCount]{};
    float groupVolumeDb[kAudioGroupCount]{};
    bool groupMuted[kAudioGroupCount]{};

    AudioListener listener{};

    std::unordered_map<AudioClipHandle, Clip> clips{};
    std::unordered_map<AudioVoiceHandle, std::unique_ptr<Voice>> voices{};
    AudioClipHandle nextClip = 1u;
    AudioVoiceHandle nextVoice = 1u;

    void ApplyGroupVolume(std::uint32_t index)
    {
        if (!initialized || index >= kAudioGroupCount)
        {
            return;
        }
        const float linear = groupMuted[index] ? 0.0f : DecibelsToLinear(groupVolumeDb[index]);
        if (index == static_cast<std::uint32_t>(AudioGroup::Master))
        {
            ma_engine_set_volume(&engine, linear);
        }
        else if (groupInitialized[index])
        {
            ma_sound_group_set_volume(&groups[index], linear);
        }
    }

    static void UninitVoice(Voice& voice)
    {
        if (voice.soundInitialized)
        {
            ma_sound_uninit(&voice.sound);
            voice.soundInitialized = false;
        }
        if (voice.bufferInitialized)
        {
            ma_audio_buffer_uninit(&voice.buffer);
            voice.bufferInitialized = false;
        }
    }

    static void ApplyVoiceVolume(Voice& voice)
    {
        if (!voice.soundInitialized)
        {
            return;
        }
        const float volume = DecibelsToLinear(voice.baseVolumeDb) * voice.fadeCurrent;
        ma_sound_set_volume(&voice.sound, std::max(volume, 0.0f));
    }

    void ReleaseVoice(AudioVoiceHandle handle)
    {
        const auto it = voices.find(handle);
        if (it == voices.end())
        {
            return;
        }
        UninitVoice(*it->second);
        voices.erase(it);
    }

    void ReleaseOldestVoice()
    {
        if (voices.empty())
        {
            return;
        }
        AudioVoiceHandle oldest = voices.begin()->first;
        for (const auto& entry : voices)
        {
            oldest = std::min(oldest, entry.first);
        }
        ReleaseVoice(oldest);
    }

    [[nodiscard]] bool InitImpl(const AudioSettings& requested)
    {
        if (initialized)
        {
            return true;
        }
        settings = SanitizeSettings(requested);

        ma_engine_config config = ma_engine_config_init();
        config.sampleRate = settings.sampleRate;
        config.channels = settings.channels;

        if (settings.backend == AudioBackend::Null)
        {
            const ma_backend backends[] = {ma_backend_null};
            const ma_context_config contextConfig = ma_context_config_init();
            if (ma_context_init(backends, 1, &contextConfig, &nullContext) != MA_SUCCESS)
            {
                MRE_ERROR("Failed to initialize the null audio context");
                return false;
            }
            nullContextInitialized = true;
            config.pContext = &nullContext;
        }

        const ma_result result = ma_engine_init(&config, &engine);
        if (result != MA_SUCCESS)
        {
            MRE_ERROR(
                "Failed to initialize the audio engine ({} backend): {}",
                settings.backend == AudioBackend::Null ? "null" : "default",
                ma_result_description(result));
            return false;
        }
        engineInitialized = true;

        for (std::uint32_t index = 0; index < kAudioGroupCount; ++index)
        {
            groupVolumeDb[index] = 0.0f;
            groupMuted[index] = false;
            groupInitialized[index] = false;
        }
        groupVolumeDb[static_cast<std::uint32_t>(AudioGroup::Master)] = settings.masterVolumeDb;

        for (std::uint32_t index = 1; index < kAudioGroupCount; ++index)
        {
            if (ma_sound_group_init(&engine, 0, nullptr, &groups[index]) != MA_SUCCESS)
            {
                MRE_WARN("Failed to create audio group {}", index);
                continue;
            }
            groupInitialized[index] = true;
            ApplyGroupVolume(index);
        }
        ApplyGroupVolume(static_cast<std::uint32_t>(AudioGroup::Master));

        listener = SanitizeListener(listener);
        initialized = true;
        MRE_INFO(
            "Audio initialized ({} Hz, {} ch, max {} voices, {} backend)",
            settings.sampleRate,
            settings.channels,
            settings.maxVoices,
            settings.backend == AudioBackend::Null ? "null" : "default");
        return true;
    }

    void ShutdownImpl()
    {
        if (!initialized && !engineInitialized)
        {
            return;
        }

        for (auto& entry : voices)
        {
            UninitVoice(*entry.second);
        }
        voices.clear();
        clips.clear();

        for (std::uint32_t index = 0; index < kAudioGroupCount; ++index)
        {
            if (groupInitialized[index])
            {
                ma_sound_group_uninit(&groups[index]);
                groupInitialized[index] = false;
            }
        }
        if (engineInitialized)
        {
            ma_engine_uninit(&engine);
            engineInitialized = false;
        }
        if (nullContextInitialized)
        {
            ma_context_uninit(&nullContext);
            nullContextInitialized = false;
        }

        initialized = false;
        MRE_INFO("Audio shut down");
    }

    AudioClipHandle LoadClipImpl(const AudioClipDesc& desc)
    {
        if (!initialized || desc.path.empty())
        {
            return kInvalidAudioClip;
        }

        if (desc.stream)
        {
            Clip clip{};
            clip.streaming = true;
            clip.path = desc.path;
            clip.channels = settings.channels;
            clip.sampleRate = settings.sampleRate;
            clip.loop = desc.loop;
            const AudioClipHandle handle = nextClip++;
            clips.emplace(handle, std::move(clip));
            return handle;
        }

        const std::string path = PathToUtf8(desc.path);
        ma_decoder_config decoderConfig =
            ma_decoder_config_init(ma_format_f32, settings.channels, settings.sampleRate);
        ma_decoder decoder{};
        if (ma_decoder_init_file(path.c_str(), &decoderConfig, &decoder) != MA_SUCCESS)
        {
            MRE_ERROR("Failed to decode audio clip '{}'", path);
            return kInvalidAudioClip;
        }

        std::vector<float> samples{};
        constexpr ma_uint64 kBlockFrames = 4096;
        std::vector<float> block(kBlockFrames * settings.channels);
        for (;;)
        {
            ma_uint64 framesRead = 0;
            const ma_result readResult =
                ma_decoder_read_pcm_frames(&decoder, block.data(), kBlockFrames, &framesRead);
            if (framesRead > 0)
            {
                const auto sampleCount = static_cast<std::size_t>(framesRead) * settings.channels;
                samples.insert(samples.end(), block.begin(), block.begin() + sampleCount);
            }
            if (readResult != MA_SUCCESS || framesRead < kBlockFrames)
            {
                break;
            }
        }
        ma_decoder_uninit(&decoder);

        if (samples.empty())
        {
            MRE_ERROR("Decoded audio clip '{}' contained no samples", path);
            return kInvalidAudioClip;
        }

        Clip clip{};
        clip.streaming = false;
        clip.path = desc.path;
        clip.samples = std::move(samples);
        clip.channels = settings.channels;
        clip.sampleRate = settings.sampleRate;
        clip.loop = desc.loop;

        const AudioClipHandle handle = nextClip++;
        clips.emplace(handle, std::move(clip));
        return handle;
    }

    AudioClipHandle CreateClipImpl(
        const AudioClipDesc& desc,
        std::span<const float> samples,
        std::uint32_t channels,
        std::uint32_t sampleRate)
    {
        if (!initialized || samples.empty() || channels == 0)
        {
            return kInvalidAudioClip;
        }

        Clip clip{};
        clip.streaming = false;
        clip.path = desc.path;
        clip.samples.assign(samples.begin(), samples.end());
        clip.channels = channels;
        clip.sampleRate = sampleRate == 0 ? settings.sampleRate : sampleRate;
        clip.loop = desc.loop;

        const AudioClipHandle handle = nextClip++;
        clips.emplace(handle, std::move(clip));
        return handle;
    }

    void ReleaseClipImpl(AudioClipHandle handle)
    {
        if (handle == kInvalidAudioClip)
        {
            return;
        }
        std::vector<AudioVoiceHandle> toStop{};
        for (const auto& entry : voices)
        {
            if (entry.second->clip == handle)
            {
                toStop.push_back(entry.first);
            }
        }
        for (const AudioVoiceHandle voice : toStop)
        {
            ReleaseVoice(voice);
        }
        clips.erase(handle);
    }

    AudioVoiceHandle PlayImpl(const AudioVoiceDesc& desc)
    {
        if (!initialized)
        {
            return kInvalidAudioVoice;
        }
        const auto clipIt = clips.find(desc.clip);
        if (clipIt == clips.end())
        {
            return kInvalidAudioVoice;
        }
        const Clip& clip = clipIt->second;

        const std::uint32_t groupIndex = GroupIndex(desc.group);
        ma_sound_group* pGroup = groupInitialized[groupIndex] ? &groups[groupIndex] : nullptr;

        if (voices.size() >= settings.maxVoices)
        {
            ReleaseOldestVoice();
        }

        auto voicePtr = std::make_unique<Voice>();
        Voice* voice = voicePtr.get();
        voice->clip = desc.clip;
        voice->group = desc.group;
        voice->spatialized = desc.spatialized && settings.spatialAudio;
        voice->looping = desc.loop || clip.loop;
        voice->baseVolumeDb = desc.volumeDb;
        voice->basePitch = std::clamp(desc.pitch, 0.01f, 16.0f);
        voice->position = desc.position;
        voice->velocity = desc.velocity;
        voice->minDistance = std::max(desc.minDistanceMeters, 0.0f);
        voice->maxDistance = std::max(desc.maxDistanceMeters, voice->minDistance);
        voice->rolloff = std::max(desc.rolloff, 0.0f);

        const ma_uint32 flags = voice->looping ? MA_SOUND_FLAG_LOOPING : 0u;
        ma_result result = MA_ERROR;

        if (clip.streaming)
        {
            const std::string path = PathToUtf8(clip.path);
            result = ma_sound_init_from_file(
                &engine,
                path.c_str(),
                MA_SOUND_FLAG_STREAM | flags,
                pGroup,
                nullptr,
                &voice->sound);
            if (result != MA_SUCCESS)
            {
                MRE_ERROR("Failed to start streamed clip '{}' ({})",
                    path, ma_result_description(result));
                return kInvalidAudioVoice;
            }
            voice->soundInitialized = true;
        }
        else
        {
            const ma_uint64 frameCount =
                clip.channels == 0 ? 0 : clip.samples.size() / clip.channels;
            ma_audio_buffer_config bufferConfig = ma_audio_buffer_config_init(
                ma_format_f32,
                clip.channels,
                frameCount,
                clip.samples.data(),
                nullptr);
            if (ma_audio_buffer_init(&bufferConfig, &voice->buffer) != MA_SUCCESS)
            {
                MRE_ERROR("Failed to allocate audio buffer for clip {}", desc.clip);
                return kInvalidAudioVoice;
            }
            voice->bufferInitialized = true;

            result = ma_sound_init_from_data_source(
                &engine,
                &voice->buffer,
                flags,
                pGroup,
                &voice->sound);
            if (result != MA_SUCCESS)
            {
                MRE_ERROR("Failed to attach audio buffer ({})", ma_result_description(result));
                UninitVoice(*voice);
                return kInvalidAudioVoice;
            }
            voice->soundInitialized = true;
        }

        ma_sound_set_looping(&voice->sound, voice->looping ? MA_TRUE : MA_FALSE);
        ma_sound_set_spatialization_enabled(&voice->sound, voice->spatialized ? MA_TRUE : MA_FALSE);
        if (voice->spatialized)
        {
            ma_sound_set_position(
                &voice->sound, voice->position.x, voice->position.y, voice->position.z);
            ma_sound_set_velocity(
                &voice->sound, voice->velocity.x, voice->velocity.y, voice->velocity.z);
            ma_sound_set_min_distance(&voice->sound, voice->minDistance);
            ma_sound_set_max_distance(&voice->sound, voice->maxDistance);
            ma_sound_set_rolloff(&voice->sound, voice->rolloff);
        }

        voice->fadeCurrent = 1.0f;
        ApplyVoiceVolume(*voice);
        ma_sound_set_pitch(&voice->sound, voice->basePitch);

        const AudioVoiceHandle handle = nextVoice++;
        voices.emplace(handle, std::move(voicePtr));
        ma_sound_start(&voice->sound);
        return handle;
    }

    void StopImpl(AudioVoiceHandle handle, float fadeSeconds)
    {
        const auto it = voices.find(handle);
        if (it == voices.end())
        {
            return;
        }
        Voice& voice = *it->second;
        if (fadeSeconds <= 0.0f || !voice.soundInitialized)
        {
            ReleaseVoice(handle);
            return;
        }
        voice.fading = true;
        voice.stopAfterFade = true;
        voice.fadeElapsed = 0.0f;
        voice.fadeDuration = fadeSeconds;
        voice.fadeFrom = voice.fadeCurrent;
        voice.fadeTo = 0.0f;
    }

    void PauseImpl(AudioVoiceHandle handle, bool paused)
    {
        const auto it = voices.find(handle);
        if (it == voices.end())
        {
            return;
        }
        Voice& voice = *it->second;
        if (!voice.soundInitialized || voice.paused == paused)
        {
            return;
        }
        voice.paused = paused;
        if (paused)
        {
            ma_sound_stop(&voice.sound);
        }
        else
        {
            ma_sound_start(&voice.sound);
        }
    }

    void StopAllImpl(float fadeSeconds)
    {
        std::vector<AudioVoiceHandle> handles{};
        handles.reserve(voices.size());
        for (const auto& entry : voices)
        {
            handles.push_back(entry.first);
        }
        for (const AudioVoiceHandle handle : handles)
        {
            StopImpl(handle, fadeSeconds);
        }
    }

    void SetVoiceTransformImpl(
        AudioVoiceHandle handle,
        const glm::vec3& position,
        const glm::vec3& velocity)
    {
        const auto it = voices.find(handle);
        if (it == voices.end())
        {
            return;
        }
        Voice& voice = *it->second;
        voice.position = position;
        voice.velocity = velocity;
        if (voice.soundInitialized && voice.spatialized)
        {
            ma_sound_set_position(&voice.sound, position.x, position.y, position.z);
            ma_sound_set_velocity(&voice.sound, velocity.x, velocity.y, velocity.z);
        }
    }

    void SetVoiceVolumeDbImpl(AudioVoiceHandle handle, float volumeDb)
    {
        const auto it = voices.find(handle);
        if (it == voices.end())
        {
            return;
        }
        Voice& voice = *it->second;
        voice.baseVolumeDb = std::isfinite(volumeDb) ? volumeDb : 0.0f;
        ApplyVoiceVolume(voice);
    }

    void SetVoicePitchImpl(AudioVoiceHandle handle, float pitch)
    {
        const auto it = voices.find(handle);
        if (it == voices.end())
        {
            return;
        }
        Voice& voice = *it->second;
        voice.basePitch = std::clamp(pitch, 0.01f, 16.0f);
        if (voice.soundInitialized)
        {
            ma_sound_set_pitch(&voice.sound, voice.basePitch);
        }
    }

    void SetListenerImpl(const AudioListener& value)
    {
        listener = SanitizeListener(value);
        if (!initialized)
        {
            return;
        }
        ma_engine_listener_set_position(
            &engine, 0, listener.position.x, listener.position.y, listener.position.z);
        ma_engine_listener_set_direction(
            &engine, 0, listener.forward.x, listener.forward.y, listener.forward.z);
        ma_engine_listener_set_world_up(&engine, 0, listener.up.x, listener.up.y, listener.up.z);
        ma_engine_listener_set_velocity(
            &engine, 0, listener.velocity.x, listener.velocity.y, listener.velocity.z);
    }

    void UpdateImpl(float deltaSeconds)
    {
        if (!initialized)
        {
            return;
        }
        const float dt = std::clamp(deltaSeconds, 0.0f, 0.25f);

        std::vector<AudioVoiceHandle> toRelease{};
        for (auto& entry : voices)
        {
            Voice& voice = *entry.second;

            if (voice.fading)
            {
                voice.fadeElapsed += dt;
                const float t = voice.fadeDuration > 0.0f
                    ? std::clamp(voice.fadeElapsed / voice.fadeDuration, 0.0f, 1.0f)
                    : 1.0f;
                voice.fadeCurrent = voice.fadeFrom + (voice.fadeTo - voice.fadeFrom) * t;
                ApplyVoiceVolume(voice);
                if (t >= 1.0f)
                {
                    voice.fading = false;
                    if (voice.stopAfterFade)
                    {
                        toRelease.push_back(entry.first);
                        continue;
                    }
                }
            }

            if (voice.spatialized && voice.soundInitialized)
            {
                float pitch = voice.basePitch;
                const glm::vec3 toSource = voice.position - listener.position;
                const float distance = glm::length(toSource);
                if (distance > 1.0e-3f)
                {
                    const glm::vec3 direction = toSource / distance;
                    const float sourceSpeed = glm::dot(voice.velocity, direction);
                    const float listenerSpeed = glm::dot(listener.velocity, direction);
                    const float doppler =
                        (kSpeedOfSoundMps + listenerSpeed) / (kSpeedOfSoundMps - sourceSpeed);
                    if (std::isfinite(doppler))
                    {
                        pitch *= std::clamp(doppler, 0.5f, 2.0f);
                    }
                }
                ma_sound_set_pitch(&voice.sound, std::clamp(pitch, 0.01f, 16.0f));
            }

            if (!voice.fading && !voice.paused && !voice.looping && voice.soundInitialized &&
                !ma_sound_is_playing(&voice.sound))
            {
                toRelease.push_back(entry.first);
            }
        }

        for (const AudioVoiceHandle handle : toRelease)
        {
            ReleaseVoice(handle);
        }
    }
};

AudioEngine::AudioEngine()
    : m_impl(std::make_unique<Impl>())
{
}

AudioEngine::~AudioEngine()
{
    Shutdown();
}

bool AudioEngine::Init(const AudioSettings& settings)
{
    return m_impl != nullptr && m_impl->InitImpl(settings);
}

void AudioEngine::Shutdown()
{
    if (m_impl != nullptr)
    {
        m_impl->ShutdownImpl();
    }
}

bool AudioEngine::IsInitialized() const
{
    return m_impl != nullptr && m_impl->initialized;
}

const AudioSettings& AudioEngine::GetSettings() const
{
    static const AudioSettings kDefaults{};
    return m_impl != nullptr ? m_impl->settings : kDefaults;
}

std::uint32_t AudioEngine::GetActiveVoiceCount() const
{
    return m_impl != nullptr ? static_cast<std::uint32_t>(m_impl->voices.size()) : 0u;
}

AudioClipHandle AudioEngine::LoadClip(const AudioClipDesc& desc)
{
    return m_impl != nullptr ? m_impl->LoadClipImpl(desc) : kInvalidAudioClip;
}

AudioClipHandle AudioEngine::CreateClip(
    const AudioClipDesc& desc,
    std::span<const float> samples,
    std::uint32_t channels,
    std::uint32_t sampleRate)
{
    return m_impl != nullptr
        ? m_impl->CreateClipImpl(desc, samples, channels, sampleRate)
        : kInvalidAudioClip;
}

void AudioEngine::ReleaseClip(AudioClipHandle clip)
{
    if (m_impl != nullptr)
    {
        m_impl->ReleaseClipImpl(clip);
    }
}

bool AudioEngine::IsClipValid(AudioClipHandle clip) const
{
    return m_impl != nullptr && m_impl->clips.find(clip) != m_impl->clips.end();
}

AudioVoiceHandle AudioEngine::Play(const AudioVoiceDesc& desc)
{
    return m_impl != nullptr ? m_impl->PlayImpl(desc) : kInvalidAudioVoice;
}

void AudioEngine::Stop(AudioVoiceHandle voice, float fadeSeconds)
{
    if (m_impl != nullptr)
    {
        m_impl->StopImpl(voice, fadeSeconds);
    }
}

void AudioEngine::Pause(AudioVoiceHandle voice, bool paused)
{
    if (m_impl != nullptr)
    {
        m_impl->PauseImpl(voice, paused);
    }
}

void AudioEngine::StopAll(float fadeSeconds)
{
    if (m_impl != nullptr)
    {
        m_impl->StopAllImpl(fadeSeconds);
    }
}

bool AudioEngine::IsVoiceValid(AudioVoiceHandle voice) const
{
    return m_impl != nullptr && m_impl->voices.find(voice) != m_impl->voices.end();
}

bool AudioEngine::IsVoicePlaying(AudioVoiceHandle voice) const
{
    if (m_impl == nullptr)
    {
        return false;
    }
    const auto it = m_impl->voices.find(voice);
    if (it == m_impl->voices.end())
    {
        return false;
    }
    const Impl::Voice& implVoice = *it->second;
    return implVoice.soundInitialized && ma_sound_is_playing(&implVoice.sound) != MA_FALSE;
}

void AudioEngine::SetVoiceTransform(
    AudioVoiceHandle voice,
    const glm::vec3& position,
    const glm::vec3& velocity)
{
    if (m_impl != nullptr)
    {
        m_impl->SetVoiceTransformImpl(voice, position, velocity);
    }
}

void AudioEngine::SetVoiceVolumeDb(AudioVoiceHandle voice, float volumeDb)
{
    if (m_impl != nullptr)
    {
        m_impl->SetVoiceVolumeDbImpl(voice, volumeDb);
    }
}

void AudioEngine::SetVoicePitch(AudioVoiceHandle voice, float pitch)
{
    if (m_impl != nullptr)
    {
        m_impl->SetVoicePitchImpl(voice, pitch);
    }
}

void AudioEngine::SetListener(const AudioListener& listener)
{
    if (m_impl != nullptr)
    {
        m_impl->SetListenerImpl(listener);
    }
}

void AudioEngine::SetGroupVolumeDb(AudioGroup group, float volumeDb)
{
    if (m_impl == nullptr || !m_impl->initialized)
    {
        return;
    }
    const std::uint32_t index = GroupIndex(group);
    m_impl->groupVolumeDb[index] = std::isfinite(volumeDb) ? volumeDb : 0.0f;
    m_impl->ApplyGroupVolume(index);
}

float AudioEngine::GetGroupVolumeDb(AudioGroup group) const
{
    if (m_impl == nullptr)
    {
        return 0.0f;
    }
    return m_impl->groupVolumeDb[GroupIndex(group)];
}

void AudioEngine::SetGroupMuted(AudioGroup group, bool muted)
{
    if (m_impl == nullptr || !m_impl->initialized)
    {
        return;
    }
    const std::uint32_t index = GroupIndex(group);
    m_impl->groupMuted[index] = muted;
    m_impl->ApplyGroupVolume(index);
}

bool AudioEngine::IsGroupMuted(AudioGroup group) const
{
    return m_impl != nullptr && m_impl->groupMuted[GroupIndex(group)];
}

void AudioEngine::Update(float deltaSeconds)
{
    if (m_impl != nullptr)
    {
        m_impl->UpdateImpl(deltaSeconds);
    }
}

} // namespace mukki
