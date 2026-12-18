// Chop's editing, apart from the screen and the card: the trim (start and end), the slice markers between them,
// finding transients, peaks and normalising. Frames are float, mono or stereo interleaved.
#pragma once
#include <cstdint>

namespace chop {

constexpr int max_slices = 99;               // the pads play 15 at a time (the octave keys page them); -01 to -99 when chopped
constexpr int max_markers = max_slices - 1;  // the boundaries between slices; the first slice starts at the trim's start

struct Frames {
    const float *data = nullptr;
    uint32_t count = 0;
    int channels = 1;
};

// A sample's trim and slices. Markers are kept sorted, strictly inside (start, end).
class Edit {
public:
    void reset(uint32_t frames) {
        frames_ = frames;
        start_ = 0;
        end_ = frames;
        count_ = 0;
    }
    uint32_t frames() const { return frames_; }
    uint32_t start() const { return start_; }
    uint32_t end() const { return end_; }
    int markers() const { return count_; }
    uint32_t marker(int i) const { return at_[i]; }
    int slices() const { return count_ + 1; }
    // Slice i (0 to slices() - 1): frames [first, last).
    void slice(int i, uint32_t &first, uint32_t &last) const {
        first = i == 0 ? start_ : at_[i - 1];
        last = i >= count_ ? end_ : at_[i];
    }
    // The slice frame `at` is in (the first before the start, the last after the end).
    int slice_at(uint32_t at) const {
        int i = 0;
        while (i < count_ && at_[i] <= at) i++;
        return i;
    }

    // Moving the trim drops the markers it passes.
    void set_start(uint32_t at);
    void set_end(uint32_t at);
    // False if full, or there is a marker (or the start or end) there already.
    bool add(uint32_t at);
    // The marker nearest `at`, or -1 with none.
    int nearest(uint32_t at) const;
    void remove(int i);
    // Moves marker i, kept between its neighbours; gives where it went.
    uint32_t move(int i, uint32_t to);
    void clear() { count_ = 0; }
    // `count` slices of equal length between start and end.
    void even(int count);
    // Markers at the transients between start and end, sensitivity 1 (only the strongest) to 10 (many); the
    // strongest max_markers if there are more. Gives the markers set.
    int detect(const Frames &frames, int sensitivity);

private:
    uint32_t frames_ = 0, start_ = 0, end_ = 0;
    uint32_t at_[max_markers] = {};
    int count_ = 0;
};

// The highest absolute sample in frames [first, last).
float peak(const Frames &frames, uint32_t first, uint32_t last);
// Multiplies frames [first, last) by gain.
void scale(float *data, int channels, uint32_t first, uint32_t last, float gain);

}  // namespace chop
