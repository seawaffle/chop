#include "edit.hpp"

namespace chop {

namespace {
constexpr uint32_t kBlock = 256;           // frames a step of the transient finder: 5.3 ms
constexpr int kHistory = 8;                // the blocks a transient is louder than: 43 ms
constexpr uint32_t kGapBlocks = 19;        // transients at least 100 ms apart
constexpr float kFloor = 0.003f;           // -50 dB: quieter blocks are never a transient

float block_level(const Frames &f, uint32_t first, uint32_t last) {   // the mean absolute sample, channels summed
    float sum = 0.0f;
    const uint32_t n = (last - first) * uint32_t(f.channels);
    const float *p = f.data + first * uint32_t(f.channels);
    for (uint32_t i = 0; i < n; i++) sum += p[i] < 0.0f ? -p[i] : p[i];
    return sum / float(last - first);
}
}  // namespace

void Edit::set_start(uint32_t at) {
    start_ = at >= end_ ? end_ - 1 : at;
    int keep = 0;
    for (int i = 0; i < count_; i++)
        if (at_[i] > start_) at_[keep++] = at_[i];
    count_ = keep;
}

void Edit::set_end(uint32_t at) {
    end_ = at > frames_ ? frames_ : at <= start_ ? start_ + 1 : at;
    int keep = 0;
    for (int i = 0; i < count_; i++)
        if (at_[i] < end_) at_[keep++] = at_[i];
    count_ = keep;
}

bool Edit::add(uint32_t at) {
    if (count_ == max_markers || at <= start_ || at >= end_) return false;
    int i = slice_at(at);
    if (i > 0 && at_[i - 1] == at) return false;
    for (int j = count_; j > i; j--) at_[j] = at_[j - 1];
    at_[i] = at;
    count_++;
    return true;
}

int Edit::nearest(uint32_t at) const {
    int best = -1;
    uint32_t distance = 0;
    for (int i = 0; i < count_; i++) {
        uint32_t d = at_[i] > at ? at_[i] - at : at - at_[i];
        if (best < 0 || d < distance) { best = i; distance = d; }
    }
    return best;
}

void Edit::remove(int i) {
    if (i < 0 || i >= count_) return;
    for (int j = i; j + 1 < count_; j++) at_[j] = at_[j + 1];
    count_--;
}

uint32_t Edit::move(int i, uint32_t to) {
    if (i < 0 || i >= count_) return to;
    uint32_t low = (i == 0 ? start_ : at_[i - 1]) + 1, high = (i + 1 == count_ ? end_ : at_[i + 1]) - 1;
    at_[i] = to < low ? low : to > high ? high : to;
    return at_[i];
}

void Edit::even(int count) {
    count_ = 0;
    count = count < 1 ? 1 : count > max_slices ? max_slices : count;
    const uint32_t length = end_ - start_;
    for (int i = 1; i < count; i++) add(start_ + uint32_t(uint64_t(length) * uint32_t(i) / uint32_t(count)));
}

int Edit::detect(const Frames &frames, int sensitivity) {
    count_ = 0;
    if (!frames.data || end_ - start_ < kBlock * 2) return 0;
    sensitivity = sensitivity < 1 ? 1 : sensitivity > 10 ? 10 : sensitivity;
    const float ratio = 1.5f + 0.5f * float(10 - sensitivity);
    // The strongest candidates so far, by how far they rise over the blocks before them.
    uint32_t found[max_markers];
    float strength[max_markers];
    int n = 0;
    float history[kHistory] = {};
    int filled = 0;
    uint32_t last = 0;
    bool any = false;
    for (uint32_t b = start_, block = 0; b + kBlock <= end_; b += kBlock, block++) {
        float level = block_level(frames, b, b + kBlock), before = 0.0f;
        for (int i = 0; i < filled; i++) before += history[i];
        before = filled ? before / float(filled) : 0.0f;
        history[block % kHistory] = level;
        if (filled < kHistory) filled++;
        if (b == start_ || level < kFloor || level < ratio * before) continue;   // the start is a slice already
        if (any && block - last < kGapBlocks) continue;
        any = true;
        last = block;
        if (b - start_ < kBlock * kGapBlocks) continue;   // too near the start to be its own slice
        float s = level / (before + 1e-6f);
        if (n < max_markers) { found[n] = b; strength[n] = s; n++; continue; }
        int weakest = 0;
        for (int i = 1; i < n; i++) if (strength[i] < strength[weakest]) weakest = i;
        if (s > strength[weakest]) { found[weakest] = b; strength[weakest] = s; }
    }
    for (int i = 0; i < n; i++) add(found[i]);
    return count_;
}

float peak(const Frames &frames, uint32_t first, uint32_t last) {
    float p = 0.0f;
    const float *d = frames.data + first * uint32_t(frames.channels);
    const uint32_t n = (last - first) * uint32_t(frames.channels);
    for (uint32_t i = 0; i < n; i++) {
        float a = d[i] < 0.0f ? -d[i] : d[i];
        if (a > p) p = a;
    }
    return p;
}

void scale(float *data, int channels, uint32_t first, uint32_t last, float gain) {
    float *d = data + first * uint32_t(channels);
    const uint32_t n = (last - first) * uint32_t(channels);
    for (uint32_t i = 0; i < n; i++) d[i] *= gain;
}

}  // namespace chop
