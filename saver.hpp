// Writing WAV files from frames in memory, in the background: each file's header, then its frames converted a
// chunk at a time (channels chosen, rate lowered, samples to the file's format), one card write after another. Up
// to max_files files a run (a sample, or its slices). Main context; the frames must stay as they are until the run
// ends.
#pragma once
#include <enaga/dsp.hpp>
#include <enaga/files.hpp>
#include <enaga/wav.hpp>

#include <cstdint>

#include "edit.hpp"

namespace chop {

// Which channels a file gets from a stereo sample (a mono sample stays mono whatever this says).
enum Channels : uint8_t { stereo, mono, left, right };

// What a file is saved as. The frames in memory are at the output rate (48 kHz); a lower rate is converted to.
struct SaveFormat {
    uint16_t encoding = enaga::wav::pcm;   // pcm (8, 16, 24 bits) or floating (32)
    uint16_t bits = 24;
    Channels channels = stereo;
    uint32_t rate = ENAGA_SAMPLE_RATE;      // at most ENAGA_SAMPLE_RATE
};

// The frames a file of `frames` frames at 48 kHz has at `rate`.
uint32_t frames_at(uint32_t frames, uint32_t rate);

class Saver {
public:
    static constexpr int max_files = max_slices;
    static constexpr uint32_t chunk_frames = 4096;
    static constexpr int path_bytes = 256;

    // Queues frames [first, last) of `frames` to `path` (replaced if it exists). False if the run is full.
    bool add(const char *path, const Frames &frames, uint32_t first, uint32_t last, const SaveFormat &format);
    // Starts the files queued (ENAGA_FILE_BUSY during a run); the result comes after take_finished().
    int32_t start();
    bool busy() const { return file_ >= 0 && file_ < count_; }
    // How far: 0 to 1, by the frames read.
    float progress() const { return total_ ? float(read_) / float(total_) : 0.0f; }
    // After the run: ENAGA_FILE_OK or the first error (the files before it were written).
    int32_t result() const { return result_; }
    // True once after a run ends (whether it wrote everything or stopped at an error).
    bool take_finished() { bool f = finished_; finished_ = false; return f; }
    void cancel();

private:
    struct Job {
        char path[path_bytes];
        Frames frames;
        uint32_t first, last;
        SaveFormat format;
    };
    static constexpr uint32_t room = chunk_frames + 8;   // outputs from a chunk of inputs, at a lower rate
    enaga::wav::Format wav_format(const Job &job) const;
    void open_next();
    void write_next();
    void written(int32_t result);
    void end(int32_t result);

    Job jobs_[max_files];
    int count_ = 0, file_ = -1;
    uint32_t at_ = 0;                  // the next frame of the current file to read
    uint32_t made_ = 0, wanted_ = 0;   // frames of the current file written, and its length
    uint32_t pending_ = 0;             // the bytes of the write under way
    uint64_t total_ = 0, read_ = 0;
    int32_t result_ = ENAGA_FILE_OK;
    bool finished_ = false;
    enaga::files::File out_;
    enaga::dsp::Resampler resampler_[2];
    float in_[2][chunk_frames];
    float made_by_[2][room];          // each channel after the rate conversion
    float frames_[2 * room];
    uint8_t buffer_[2 * room * 4];     // a chunk as written: valid until its write is done
};

}  // namespace chop
