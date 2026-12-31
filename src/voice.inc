// Spoken directions: the .voice assets (24 kHz mono IMA ADPCM from upstream x3GPS) decoded and
// played through PengVIn's audio API. Included inside x3gps.cpp's anonymous namespace.
namespace voice_impl {

constexpr int kRate = 24000;
constexpr uint32_t kVoiceSlot = 0;
constexpr int kStep[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060,
    1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484,
    7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
constexpr int kTurnStep[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

struct VoiceFile {
    bool tried = false, ok = false;
    std::vector<uint8_t> bytes;
    uint32_t counts[voice_detail::kClipCount + 1] = {};
    size_t offsets[voice_detail::kClipCount] = {};
};

VoiceFile g_voices[voice_detail::kVoices];
std::mutex g_voice_lock;
std::vector<float> g_playing;
std::atomic<uint64_t> g_until{0};
std::atomic<uint64_t> g_ordered_at{0};
bool g_failed_logged = false;

void decode(const uint8_t* from, int samples, short* out)
{
    int now = 0, index = 0;
    for (int i = 0; i < samples; ++i) {
        const int nibble = i & 1 ? from[i / 2] >> 4 : from[i / 2] & 15, step = kStep[index];
        int moved = step >> 3;
        if (nibble & 4) moved += step;
        if (nibble & 2) moved += step >> 1;
        if (nibble & 1) moved += step >> 2;
        now = std::clamp(nibble & 8 ? now - moved : now + moved, -32768, 32767);
        index = std::clamp(index + kTurnStep[nibble & 7], 0, 88);
        out[i] = static_cast<short>(now);
    }
}

const char* voice_name(int voice) { return voice == 1 ? "calm" : voice == 2 ? "dry" : "vice"; }

VoiceFile& load(int voice)
{
    VoiceFile& v = g_voices[voice - 1];
    if (v.tried)
        return v;
    v.tried = true;
    if (!H)
        return v;
    std::string dir(reinterpret_cast<const char*>(H->mod_dir.data), H->mod_dir.len);
    if (dir.empty())
        return v;
    std::string path = dir;
    if (!path.empty() && path.back() != '/')
        path += '/';
    path += "assets/";
    path += voice_name(voice);
    path += ".voice";
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return v;
    file.seekg(0, std::ios::end);
    const std::streamoff size = file.tellg();
    file.seekg(0, std::ios::beg);
    if (size <= 8 || size > 16 * 1024 * 1024)
        return v;
    v.bytes.resize(static_cast<size_t>(size));
    if (!file.read(reinterpret_cast<char*>(v.bytes.data()), size))
        return v;
    if (std::memcmp(v.bytes.data(), "X3V1", 4) != 0 || v.bytes.size() < 4 + sizeof v.counts)
        return v;
    std::memcpy(v.counts, v.bytes.data() + 4, sizeof v.counts);
    if (v.counts[0] != voice_detail::kClipCount)
        return v;
    size_t at = 4 + sizeof v.counts;
    for (int i = 0; i < voice_detail::kClipCount; ++i) {
        const size_t bytes = (static_cast<size_t>(v.counts[i + 1]) + 1) / 2;
        if (at > v.bytes.size() || bytes > v.bytes.size() - at)
            return v;
        v.offsets[i] = at;
        at += bytes;
    }
    v.ok = true;
    return v;
}

} // namespace voice_impl

int voice_clip(int voice, int clip, short* out)
{
    if (voice < 1 || voice > voice_detail::kVoices || clip < 0 || clip >= voice_detail::kClipCount)
        return 0;
    voice_impl::VoiceFile& v = voice_impl::load(voice);
    if (!v.ok)
        return 0;
    const int samples = static_cast<int>(v.counts[clip + 1]);
    if (out)
        voice_impl::decode(v.bytes.data() + v.offsets[clip], samples, out);
    return samples;
}

void voice_say(int voice, int volume, int clip, int then = -1)
{
    if (!H || !H->audio.clip_play_pcm) {
        if (!voice_impl::g_failed_logged) {
            voice_impl::g_failed_logged = true;
            logf("voice: no audio playback in this PengVIn build: spoken directions off");
        }
        return;
    }
    std::lock_guard<std::mutex> lock(voice_impl::g_voice_lock);
    const uintptr_t ctx = H->audio.ctx;
    if (voice <= 0 || clip < 0 || clip >= voice_detail::kClipCount) {
        if (H->audio.clip_stop)
            H->audio.clip_stop(ctx, voice_impl::kVoiceSlot);
        voice_impl::g_playing.clear();
        voice_impl::g_until = 0;
        return;
    }
    auto append = [&](int which) {
        if (which < 0)
            return;
        const int samples = voice_clip(voice, which, nullptr);
        if (samples <= 0)
            return;
        const size_t at = voice_impl::g_playing.size();
        voice_impl::g_playing.resize(at + static_cast<size_t>(samples));
        std::vector<short> raw(static_cast<size_t>(samples));
        voice_clip(voice, which, raw.data());
        for (int i = 0; i < samples; ++i)
            voice_impl::g_playing[at + static_cast<size_t>(i)] = static_cast<float>(raw[static_cast<size_t>(i)]) / 32768.0f;
    };
    voice_impl::g_playing.clear();
    append(clip);
    append(then);
    if (voice_impl::g_playing.empty()) {
        voice_impl::g_until = 0;
        return;
    }
    voice_impl::g_playing.resize(voice_impl::g_playing.size() + voice_impl::kRate / 20, 0.0f); // tail
    const float gain = std::clamp(volume, 0, 100) / 100.0f;
    const uint64_t now = now_ms();
    if (H->audio.clip_play_pcm(ctx, voice_impl::kVoiceSlot, voice_impl::kRate, 1, voice_impl::g_playing.data(),
                               voice_impl::g_playing.size(), gain)) {
        voice_impl::g_until = now + voice_impl::g_playing.size() * 1000 / voice_impl::kRate + 150;
        voice_impl::g_ordered_at = now;
    } else {
        voice_impl::g_until = 0;
    }
}

bool voice_busy()
{
    if (!H || !H->audio.clip_play_pcm)
        return false;
    const uint64_t now = now_ms();
    if (now < voice_impl::g_until.load())
        return true;
    if (H->audio.clip_is_playing && H->audio.clip_is_playing(H->audio.ctx, voice_impl::kVoiceSlot))
        return true;
    return false;
}

void voice_shutdown()
{
    if (H && H->audio.clip_stop)
        H->audio.clip_stop(H->audio.ctx, voice_impl::kVoiceSlot);
    voice_impl::g_until = 0;
}
