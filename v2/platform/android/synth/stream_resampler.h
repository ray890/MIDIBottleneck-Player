// converts the built-in synth's 22,050 Hz audio to the phone's own output rate (48,000 Hz on most phones), so
// the audio output can be opened at the phone's rate. Android gives a stream at its own rate the fast, low-latency mixing path;
// a 22,050 Hz stream goes through the normal mixer and Android's resampler, with larger buffers (measured on the Sony XQ-DQ72:
// see internal design notes).
//
// Method: a polyphase windowed-sinc filter (24 taps per output sample, Kaiser window, cut-off at 0.45 of the input rate), exact
// for a rational ratio out/in = L/M (48000/22050 = 320/147: 320 phases). One output frame costs 24 multiply-adds per channel
// (about 2.3 million per second at 48 kHz stereo: a few percent of one phone core at most). Delay: 12 input frames (0.5 ms).
// The caller pulls input in one piece per output buffer (input_needed() frames, then process()). No allocation after setup.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace midibn {
namespace android {

class StreamResampler {
public:
    static const int kTaps = 24;          // filter length in input frames
    static const int kMaxPhases = 2048;   // ratios needing more phases are refused (setup)

    // False when the ratio is not supported (the AAudio output then does not start, and OpenSL ES is used). Channels: 1 or 2.
    bool setup(int in_rate, int out_rate, int channels)
    {
        in_rate_ = in_rate; out_rate_ = out_rate; channels_ = channels;
        lim_params_ = lim_params(out_rate);   // the final limiter's hold (20 ms) and release (99 ms) at the output rate
        lim_stats_ = LimStats();
        if (in_rate <= 0 || out_rate <= 0 || channels < 1 || channels > 2) return false;
        const int g = gcd(in_rate, out_rate);
        L_ = out_rate / g;
        M_ = in_rate / g;
        if (L_ > kMaxPhases) return false;
        // Cut-off below both Nyquist frequencies, relative to the input rate.
        const double cutoff = 0.45 * (out_rate < in_rate ? static_cast<double>(out_rate) / in_rate : 1.0);
        coef_.assign(static_cast<size_t>(L_) * kTaps, 0.0f);
        const double beta = 7.0, i0beta = bessel_i0(beta);
        for (int p = 0; p < L_; ++p) {
            const double frac = static_cast<double>(p) / L_;   // output position between input frames base and base + 1
            double sum = 0;
            for (int j = 0; j < kTaps; ++j) {
                const double x = (j - (kTaps / 2 - 1)) - frac;   // distance from the output position, in input frames
                const double t = x / (kTaps / 2.0);
                const double w = (t <= -1.0 || t >= 1.0) ? 0.0 : bessel_i0(beta * std::sqrt(1.0 - t * t)) / i0beta;
                const double s = x == 0.0 ? 2.0 * cutoff : std::sin(2.0 * kPi * cutoff * x) / (kPi * x);
                coef_[static_cast<size_t>(p) * kTaps + j] = static_cast<float>(s * w);
                sum += s * w;
            }
            for (int j = 0; j < kTaps; ++j) coef_[static_cast<size_t>(p) * kTaps + j] = static_cast<float>(coef_[static_cast<size_t>(p) * kTaps + j] / sum);
        }
        reset();
        return true;
    }

    void reset()
    {
        // The history starts as silence (kTaps - 1 frames before the first input frame), phase 0.
        hist_.assign(static_cast<size_t>(kTaps - 1) * channels_, 0);
        lim_gain_ = kUnity;
        lim_hold_ = 0;
        base_ = 0;
        phase_ = 0;
    }

    int in_rate() const { return in_rate_; }
    int out_rate() const { return out_rate_; }
    bool identity() const { return L_ == 1 && M_ == 1; }

    // Input frames that must be appended (process's `in`) to make `out_frames` output frames.
    size_t input_needed(size_t out_frames) const
    {
        if (out_frames == 0) return 0;
        // The last output frame reads input frames up to base + advance + kTaps - 1 (history counted from base).
        const uint64_t advance = (static_cast<uint64_t>(phase_) + static_cast<uint64_t>(out_frames - 1) * M_) / L_;
        const uint64_t needed = base_ + advance + kTaps;   // frames of history + new input that must exist
        const uint64_t have = hist_.size() / channels_;
        return needed > have ? static_cast<size_t>(needed - have) : 0;
    }

    // Appends `in_frames` input frames (exactly input_needed(out_frames)) and writes `out_frames` output frames.
    // `limit` = the synth's output limiter is on. The conversion makes peaks between the input samples, so a signal
    // the limiter held at its ceiling came out up to +2.3 dBFS over full scale and was hard-clipped here (host renders: 1.3-8.6 %
    // of 48 kHz samples). With `limit`, the converted values (rounded exactly as clip() rounds, not yet saturated) pass a final
    // limiter with the ceiling and the per-sample attack and release of the synth's own (eas_mixer.c MIDIBN_LimitFrames), so the
    // limiter stays the last stage (decision 015): no output sample is over 32766, and while its gain is unity the output is
    // exactly what it is without `limit`. Its look-ahead is the out_frames of one call (one piece of an AAudio callback).
    void process(const int16_t* in, size_t in_frames, int16_t* out, size_t out_frames, bool limit = false)
    {
        const int ch = channels_;
        hist_.insert(hist_.end(), in, in + in_frames * ch);
        if (limit && lim_.size() < out_frames * ch) lim_.resize(out_frames * ch);   // reserve() makes room in advance
        if (limit && need_.size() < out_frames) need_.resize(out_frames);
        for (size_t n = 0; n < out_frames; ++n) {
            const float* c = &coef_[static_cast<size_t>(phase_) * kTaps];
            const int16_t* s = &hist_[static_cast<size_t>(base_) * ch];
            float a = 0, b = 0;
            if (ch == 2) {
                for (int j = 0; j < kTaps; ++j) { a += c[j] * s[2 * j]; b += c[j] * s[2 * j + 1]; }
                if (limit) { lim_[2 * n] = round_value(a); lim_[2 * n + 1] = round_value(b); }
                else { out[2 * n] = clip(a); out[2 * n + 1] = clip(b); }
            } else {
                for (int j = 0; j < kTaps; ++j) a += c[j] * s[j];
                if (limit) lim_[n] = round_value(a);
                else out[n] = clip(a);
            }
            phase_ += M_;
            while (phase_ >= L_) { phase_ -= L_; ++base_; }
        }
        if (limit) limit_frames(lim_.data(), out, out_frames, ch, need_.data(), lim_gain_, lim_hold_, lim_params_, &lim_stats_);
        else { lim_gain_ = kUnity; lim_hold_ = 0; }
        // Drop the history no longer needed (keep from base_ on).
        if (base_ > 0) {
            hist_.erase(hist_.begin(), hist_.begin() + static_cast<std::ptrdiff_t>(base_) * ch);
            base_ = 0;
        }
    }

    // Reserve room so process() does not allocate for buffers up to `max_out_frames`.
    void reserve(size_t max_out_frames)
    {
        hist_.reserve((static_cast<size_t>(kTaps) + max_out_frames * M_ / L_ + 4) * channels_ + 64);
        lim_.reserve(max_out_frames * channels_);
        need_.reserve(max_out_frames);
    }

    // The final limiter's gain now (16.16; kUnity = unity), for tests.
    int32_t limiter_gain() const { return lim_gain_; }

    // the limiter of eas_mixer.c MIDIBN_LimitCore on `frames` frames of `ch` channels (1 or 2) of `buf` (in
    // place), writing the 16-bit result to `out`. One gain for all channels; the gain needed for a frame is ceiling / peak; looking
    // ahead inside these frames, the gain falls by at most kAttackSlope per sample. Then (the same law as eas_mixer.c,
    // see there): after the gain was pulled down, or while peaks need about the present gain (within 1/64), it holds for
    // `p.hold_len` samples (20 ms); then it recovers in the dB domain with a time constant of 99 ms (the old linear release moved the
    // gain at audio rate under deep reduction: distortion). `need` has room for `frames`; `gain` (16.16) and `hold` carry over
    // between calls. `st`, if given, counts the output samples at +-kCeiling and keeps the smallest lowest / highest gain ratio of
    // one call. While the gain is unity and no frame passes the ceiling, the output is exactly the input. Returns true if it limited.
    struct LimParams { int32_t hold_len; int32_t a24; };
    struct LimStats { uint64_t ceiling_hits = 0; int32_t swing_ratio = kUnity; };
    static LimParams lim_params(int rate)
    {
        LimParams p;
        p.hold_len = rate > 0 ? rate / 50 : 960;
        p.a24 = static_cast<int32_t>((16777216LL * 1000 + 99LL * (rate > 0 ? rate : 48000) / 2) / (99LL * (rate > 0 ? rate : 48000)));
        return p;
    }
    static int32_t release_step(int32_t g, int32_t a24)
    {
        static const int32_t neg_ln[33] = {   // -ln(x / 65536) * 65536 for x = 32768 + 1024 i (eas_mixer.c midibnNegLn)
            45426, 43409, 41453, 39553, 37707, 35911, 34164, 32461, 30802, 29184, 27605, 26063, 24556, 23083, 21643, 20233, 18854,
            17502, 16178, 14880, 13608, 12360, 11135, 9932, 8751, 7591, 6451, 5331, 4230, 3146, 2081, 1032, 0};
        int32_t x = g, e = 0;
        while (x < 32768) { x <<= 1; ++e; }
        const int32_t i = (x - 32768) >> 10, f = (x - 32768) & 1023;
        const int32_t ln = e * 45426 + neg_ln[i] - (((neg_ln[i] - neg_ln[i + 1]) * f) >> 10);
        return g + static_cast<int32_t>((static_cast<long long>(g * a24) * ln + ((1LL << 40) - 1)) >> 40);
    }
    static bool limit_frames(int32_t* buf, int16_t* out, size_t frames, int ch, int32_t* need, int32_t& gain, int32_t& hold,
                             const LimParams& p, LimStats* st = nullptr)
    {
        int32_t g = gain, h = hold;
        bool limited = false;
        if (g <= 0 || g > kUnity) g = kUnity;
        if (h < 0 || h > p.hold_len) h = 0;
        if (frames == 0) { gain = g; hold = h; return false; }
        for (size_t k = 0; k < frames; ++k) {
            long long peak = 0;
            for (int c = 0; c < ch; ++c) {
                const long long v = buf[k * ch + c];
                const long long m = v < 0 ? -v : v;
                if (m > peak) peak = m;
            }
            if (peak > kCeiling) {
                const long long n = (static_cast<long long>(kCeiling) << 16) / peak;
                need[k] = n < 1 ? 1 : static_cast<int32_t>(n);
            } else {
                need[k] = kUnity;
            }
        }
        for (size_t k = frames - 1; k-- > 0;)   // look ahead: the gain may fall by at most the slope per sample
            if (need[k] > need[k + 1] + kAttackSlope) need[k] = need[k + 1] + kAttackSlope;
        int32_t lo = g, hi = g;
        uint64_t hits = 0;
        for (size_t k = 0; k < frames; ++k) {
            const int32_t n = need[k];
            if (n < g) { g = n; h = p.hold_len; }                          // attack
            else if (g < kUnity) {
                if (n < kUnity && n - g <= (g >> 6)) h = p.hold_len;       // a peak needs about the present gain: hold it
                else if (h > 0) --h;
                else { int32_t rel = release_step(g, p.a24); if (rel > n) rel = n; g = rel > kUnity ? kUnity : rel; }
            }
            if (g < kUnity) { limited = true; if (g < lo) lo = g; if (g > hi) hi = g; } else hi = kUnity;
            for (int c = 0; c < ch; ++c) {
                long long o = g < kUnity ? (static_cast<long long>(buf[k * ch + c]) * g) >> 16 : buf[k * ch + c];
                if (o > 32767) o = 32767; else if (o < -32768) o = -32768;   // backstop; the gain keeps the values under the ceiling
                if (o >= kCeiling || o <= -kCeiling) ++hits;
                buf[k * ch + c] = static_cast<int32_t>(o);
                out[k * ch + c] = static_cast<int16_t>(o);
            }
        }
        if (st) {
            st->ceiling_hits += hits;
            if (lo < hi) {
                const int32_t r = static_cast<int32_t>((static_cast<long long>(lo) << 16) / hi);
                if (r < st->swing_ratio) st->swing_ratio = r;
            }
        }
        gain = g;
        hold = h;
        return limited;
    }
    // the final limiter's counters since setup(): output samples at +-kCeiling, smallest lowest / highest gain ratio
    // within one call (16.16; kUnity = the gain never moved within a call).
    LimStats limiter_stats() const { return lim_stats_; }

    static constexpr int32_t kCeiling = 32766;     // eas_mixer.c MIDIBN_CEILING
    static constexpr int32_t kAttackSlope = 1024;  // MIDIBN_ATTACK_SLOPE (16.16 per sample)
    static constexpr int32_t kUnity = 65536;

private:
    static constexpr double kPi = 3.14159265358979323846;
    static int gcd(int a, int b) { while (b) { const int t = a % b; a = b; b = t; } return a; }
    static double bessel_i0(double x)
    {
        double sum = 1, term = 1;
        for (int k = 1; k < 40; ++k) { term *= (x / (2 * k)) * (x / (2 * k)); sum += term; if (term < 1e-12 * sum) break; }
        return sum;
    }
    // The value clip() would round to, not saturated (bounded far outside 16 bits so the conversion stays defined).
    static int32_t round_value(float v)
    {
        v = v < 0 ? v - 0.5f : v + 0.5f;
        return static_cast<int32_t>(v > 1.0e9f ? 1.0e9f : (v < -1.0e9f ? -1.0e9f : v));
    }
    static int16_t clip(float v)
    {
        v = v < 0 ? v - 0.5f : v + 0.5f;
        return static_cast<int16_t>(v > 32767.0f ? 32767.0f : (v < -32768.0f ? -32768.0f : v));
    }

    int in_rate_ = 0, out_rate_ = 0, channels_ = 2, L_ = 1, M_ = 1;
    std::vector<float> coef_;
    std::vector<int16_t> hist_;   // input frames from base_ on (interleaved)
    uint64_t base_ = 0;           // first history frame the next output frame reads
    int phase_ = 0;               // 0 .. L_-1: position of the next output frame between base_+11 and base_+12, in 1/L_
    std::vector<int32_t> lim_;    // converted values before the final limiter (interleaved)
    std::vector<int32_t> need_;   // the final limiter's gain needed per frame
    int32_t lim_gain_ = kUnity;   // the final limiter's gain (16.16), carried between calls
    int32_t lim_hold_ = 0;        // its hold samples left
    LimParams lim_params_ = lim_params(48000);   // its hold and release at the output rate (setup)
    LimStats lim_stats_;
};

} // namespace android
} // namespace midibn
