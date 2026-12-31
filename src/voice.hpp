// Voice clips and playback for the spoken directions (port of upstream voice.hpp/voice.cpp).
#pragma once
#include <cstdint>

namespace voice_detail {

enum VoiceClip : int {
    kClipChime,
    kClipStart,
    kClipWrongWay,
    kClipArrived,
    kClipCall,
    kClipLead = kClipCall + 5 * 5,
    kClipThen = kClipLead + 5 * 4,
    kClipCount = kClipThen + 5,
};
enum VoiceAct : int { kActLeft, kActRight, kActKeepLeft, kActKeepRight, kActUTurn };
constexpr int kVoices = 3;
constexpr int clip_call(int hundreds, int act) { return kClipCall + hundreds * 5 + act; }
constexpr int clip_lead(int hundreds, int act) { return kClipLead + hundreds * 4 + act; }
constexpr int clip_then(int act) { return kClipThen + act; }

} // namespace voice_detail
using namespace voice_detail;

int voice_clip(int voice, int clip, short* out);
void voice_say(int voice, int volume, int clip, int then = -1);
bool voice_busy();
void voice_shutdown();
