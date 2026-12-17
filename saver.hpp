// Writing WAV files from frames in memory, in the background: each file's header, then its frames converted a
// chunk at a time, one card write after another. Up to max_files files a run (a sample, or its slices). Main
// context; the frames must stay as they are until done().
#pragma once
#include <enaga/files.hpp>
#include <enaga/wav.hpp>

#include <cstdint>

#include "edit.hpp"

namespace chop {

// What a file is saved as: its encoding and bits, and stereo or mono (the channels averaged).
struct SaveFormat {
    uint16_t encoding = enaga::wav::pcm;
    uint16_t bits = 24;
    bool mono = false;
};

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
    // How far: 0 to 1, by the frames written.
    float progress() const { return total_ ? float(written_) / float(total_) : 0.0f; }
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
    void open_next();
    void write_next();
    void written(int32_t result);
    void end(int32_t result);

    Job jobs_[max_files];
    int count_ = 0, file_ = -1;
    uint32_t at_ = 0;                  // the next frame of the current file
    uint32_t pending_ = 0;             // the bytes of the write under way
    uint64_t total_ = 0, written_ = 0;
    int32_t result_ = ENAGA_FILE_OK;
    bool finished_ = false;
    enaga::files::File out_;
    float mono_[chunk_frames];
    uint8_t buffer_[chunk_frames * 2 * 4];   // a chunk as written: valid until its write is done
};

}  // namespace chop
