#pragma once

#include <cstdint>
#include <string>

#include "Audio/AudioSettings.h"
#include "Core/Game/GameModule.h"

namespace mukki
{

class AudioEngine;

// Host-side playback helper for the generic GameAudioLoop presentation request (engine/vehicle
// loops). Game modules describe the desired loop; the host owns the miniaudio backend and an
// optional synthesized fallback loop for demos without an authored clip asset.
class GameAudioHost
{
public:
    void Shutdown(AudioEngine& audio);
    void Update(AudioEngine& audio, const GameAudioLoop& loop);

private:
    void EnsureClip(AudioEngine& audio, const GameAudioLoop& loop);
    void ReleaseClip(AudioEngine& audio);

    std::string m_clipPath{};
    AudioClipHandle m_clip = kInvalidAudioClip;
    AudioVoiceHandle m_voice = kInvalidAudioVoice;
    bool m_running = false;
    bool m_loop = true;
};

} // namespace mukki
