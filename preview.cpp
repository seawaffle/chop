#include "preview.hpp"

#include <cmath>

namespace chop {

namespace {
constexpr int kRoom = 2 * ENAGA_BLOCK_FRAMES + 32;   // a block's outputs from either converter, with room over
}

uint32_t Preview::delay_for(uint32_t rate) {
    if (rate >= ENAGA_SAMPLE_RATE) return 0;
    // Each converter's outputs need TAPS / 2 inputs after them: the down converter's at 48 kHz, the up one's at
    // the lower rate (longer at 48 kHz); and a block over, as the up converter gives its outputs in bursts.
    const uint32_t half = ENAGA_RESAMPLE_TAPS / 2;
    return half + (half * ENAGA_SAMPLE_RATE + rate - 1) / rate + ENAGA_BLOCK_FRAMES;
}

bool Preview::set(const SaveFormat &format, float gain) {
    gain_ = gain;
    bits_ = format.bits;
    encoding_ = format.encoding;
    channels_ = format.channels;
    const uint32_t rate = format.rate == 0 || format.rate > ENAGA_SAMPLE_RATE ? ENAGA_SAMPLE_RATE : format.rate;
    if (rate == chains_[active_].rate) return true;
    if (taken_ != active_) return false;           // audio has not taken the last chain yet
    const uint32_t other = 1 - active_;            // not audio's: it uses active_
    Chain &chain = chains_[other];
    if (rate != ENAGA_SAMPLE_RATE) {
        chain.down[0].init(ENAGA_SAMPLE_RATE, rate);
        chain.down[1].init(chain.down[0]);
        chain.up[0].init(rate, ENAGA_SAMPLE_RATE);
        chain.up[1].init(chain.up[0]);
    }
    chain.rate = rate;
    active_ = other;                               // last: audio takes it from here
    return true;
}

void Preview::restart() { fresh_ = true; }

void Preview::round(float *x, int n) const {
    if (encoding_ == 3) return;                    // float: as it is
    const float scale = float(1u << (bits_ - 1)), top = scale - 1.0f;
    const float inverse = 1.0f / scale;
    for (int i = 0; i < n; i++) {
        float v = std::floor(x[i] * scale + 0.5f);
        x[i] = (v < -scale ? -scale : v > top ? top : v) * inverse;
    }
}

// One channel down to the chain's rate, rounded, and up again into its fifo.
void Preview::convert(Chain &chain, int c, const float *in, int n) {
    float low[kRoom], high[kRoom];
    int used = 0;
    int m = chain.down[c].process(in, n, low, kRoom, used);
    round(low, m);
    for (int at = 0;;) {
        int k = chain.up[c].process(low + at, m - at, high, kRoom, used);
        for (int i = 0; i < k; i++) {
            if (write_[c] - read_[c] < fifo_frames) fifo_[c][write_[c]++ % fifo_frames] = high[i];
        }
        at += used;
        if ((k < kRoom && at >= m) || (!k && !used)) break;   // all taken and nothing more waiting
    }
}

void Preview::process(float *left, float *right, int n) {
    const uint32_t a = active_;
    if (a != taken_) { taken_ = a; fresh_ = true; }
    Chain &chain = chains_[a];
    const bool converting = chain.rate != ENAGA_SAMPLE_RATE;
    if (fresh_) {                                  // the converters emptied, their delay as silence
        for (int c = 0; c < 2; c++) {
            if (converting) { chain.down[c].reset(); chain.up[c].reset(); }
            read_[c] = 0;
            write_[c] = delay_for(chain.rate);
            for (uint32_t i = 0; i < write_[c]; i++) fifo_[c][i] = 0.0f;
        }
        fresh_ = false;
    }
    const float g = gain_;
    const uint32_t channels = channels_;
    for (int i = 0; i < n; i++) {
        float l = left[i] * g, r = right[i] * g;
        if (channels == Channels::mono) l = 0.5f * (l + r);
        else if (channels == Channels::right) l = r;
        left[i] = l;
        right[i] = r;
    }
    const int count = channels == Channels::stereo ? 2 : 1;
    float *x[2] = {left, right};
    for (int c = 0; c < count; c++) {
        if (!converting) { round(x[c], n); continue; }
        convert(chain, c, x[c], n);
        for (int i = 0; i < n; i++)
            x[c][i] = read_[c] != write_[c] ? fifo_[c][read_[c]++ % fifo_frames] : 0.0f;   // short: silence
    }
    if (count == 1) for (int i = 0; i < n; i++) right[i] = left[i];
}

}  // namespace chop
