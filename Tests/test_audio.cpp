#include "Audio/AudioEngine.h"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

namespace
{

mukki::AudioSettings NullSettings()
{
    mukki::AudioSettings settings{};
    settings.backend = mukki::AudioBackend::Null;
    return settings;
}

TEST(Audio, DecibelConversion)
{
    EXPECT_NEAR(mukki::DecibelsToLinear(0.0f), 1.0f, 1.0e-4f);
    EXPECT_NEAR(mukki::LinearToDecibels(1.0f), 0.0f, 1.0e-3f);
    EXPECT_NEAR(mukki::LinearToDecibels(mukki::DecibelsToLinear(-6.0f)), -6.0f, 1.0e-3f);
    EXPECT_LE(mukki::DecibelsToLinear(-144.0f), 0.0f);
    EXPECT_NEAR(mukki::DecibelsToLinear(-6.0f), 0.50118723f, 1.0e-4f);
}

TEST(Audio, NullBackendInitShutdown)
{
    mukki::AudioEngine engine;
    EXPECT_FALSE(engine.IsInitialized());
    EXPECT_TRUE(engine.Init(NullSettings()));
    EXPECT_TRUE(engine.IsInitialized());
    engine.Shutdown();
    EXPECT_FALSE(engine.IsInitialized());
}

TEST(Audio, CreateClipPlayAndStop)
{
    mukki::AudioEngine engine;
    ASSERT_TRUE(engine.Init(NullSettings()));

    constexpr std::uint32_t kSampleRate = 48000;
    constexpr std::uint32_t kFrames = kSampleRate / 2;
    std::vector<float> samples(kFrames);
    for (std::uint32_t frame = 0; frame < kFrames; ++frame)
    {
        samples[frame] =
            std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(frame) / kSampleRate);
    }

    mukki::AudioClipDesc clipDesc{};
    clipDesc.group = mukki::AudioGroup::Sfx;
    const mukki::AudioClipHandle clip = engine.CreateClip(clipDesc, samples, 1u, kSampleRate);
    EXPECT_NE(clip, mukki::kInvalidAudioClip);
    EXPECT_TRUE(engine.IsClipValid(clip));

    mukki::AudioVoiceDesc voiceDesc{};
    voiceDesc.clip = clip;
    voiceDesc.spatialized = false;
    const mukki::AudioVoiceHandle voice = engine.Play(voiceDesc);
    EXPECT_NE(voice, mukki::kInvalidAudioVoice);
    EXPECT_TRUE(engine.IsVoiceValid(voice));
    EXPECT_TRUE(engine.IsVoicePlaying(voice));

    engine.Stop(voice);
    EXPECT_FALSE(engine.IsVoiceValid(voice));

    engine.ReleaseClip(clip);
    EXPECT_FALSE(engine.IsClipValid(clip));
    engine.Shutdown();
}

TEST(Audio, GroupVolumeAndMute)
{
    mukki::AudioEngine engine;
    ASSERT_TRUE(engine.Init(NullSettings()));

    engine.SetGroupVolumeDb(mukki::AudioGroup::Sfx, -6.0f);
    EXPECT_NEAR(engine.GetGroupVolumeDb(mukki::AudioGroup::Sfx), -6.0f, 1.0e-4f);

    engine.SetGroupMuted(mukki::AudioGroup::Sfx, true);
    EXPECT_TRUE(engine.IsGroupMuted(mukki::AudioGroup::Sfx));
    engine.SetGroupMuted(mukki::AudioGroup::Sfx, false);
    EXPECT_FALSE(engine.IsGroupMuted(mukki::AudioGroup::Sfx));

    engine.Shutdown();
}

TEST(Audio, InvalidHandlesAreSafe)
{
    mukki::AudioEngine engine;
    ASSERT_TRUE(engine.Init(NullSettings()));

    engine.Stop(mukki::kInvalidAudioVoice);
    engine.Pause(1234u, true);
    engine.SetVoiceTransform(1234u, glm::vec3{1.0f}, glm::vec3{0.0f});
    EXPECT_FALSE(engine.IsVoiceValid(1234u));
    EXPECT_FALSE(engine.IsClipValid(99u));
    engine.ReleaseClip(99u);

    engine.Shutdown();
}

TEST(Audio, VoiceTransformListenerAndDoppler)
{
    mukki::AudioEngine engine;
    ASSERT_TRUE(engine.Init(NullSettings()));

    std::vector<float> silence(48000u, 0.0f);
    const mukki::AudioClipHandle clip =
        engine.CreateClip(mukki::AudioClipDesc{}, silence, 1u, 48000u);
    ASSERT_NE(clip, mukki::kInvalidAudioClip);

    mukki::AudioVoiceDesc desc{};
    desc.clip = clip;
    desc.spatialized = true;
    desc.loop = true;
    desc.position = glm::vec3{1.0f, 2.0f, 3.0f};
    const mukki::AudioVoiceHandle voice = engine.Play(desc);
    ASSERT_NE(voice, mukki::kInvalidAudioVoice);

    engine.SetVoiceTransform(voice, glm::vec3{4.0f, 5.0f, 6.0f}, glm::vec3{1.0f, 0.0f, 0.0f});
    engine.SetVoiceVolumeDb(voice, -12.0f);
    engine.SetVoicePitch(voice, 1.5f);

    mukki::AudioListener listener{};
    listener.position = glm::vec3{0.0f};
    listener.forward = glm::vec3{0.0f, 0.0f, -1.0f};
    listener.up = glm::vec3{0.0f, 1.0f, 0.0f};
    listener.velocity = glm::vec3{0.0f, 0.0f, 10.0f};
    engine.SetListener(listener);
    engine.Update(1.0f / 60.0f);

    EXPECT_TRUE(engine.IsVoiceValid(voice));
    engine.Stop(voice);
    engine.Shutdown();
}

} // namespace
