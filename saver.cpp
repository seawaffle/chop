#include "saver.hpp"

#include <enaga/ui.hpp>

namespace chop {

namespace {
enaga::wav::Format wav_format(const Frames &frames, const SaveFormat &format) {
    enaga::wav::Format f;
    f.encoding = format.encoding;
    f.bits = format.bits;
    f.channels = uint16_t(format.mono ? 1 : frames.channels);
    f.rate = ENAGA_SAMPLE_RATE;
    return f;
}
}  // namespace

bool Saver::add(const char *path, const Frames &frames, uint32_t first, uint32_t last, const SaveFormat &format) {
    if (busy() || count_ == max_files || last <= first) return false;
    Job &job = jobs_[count_++];
    enaga::ui::detail::copy(job.path, path_bytes, path);
    job.frames = frames;
    job.first = first;
    job.last = last;
    job.format = format;
    return true;
}

int32_t Saver::start() {
    if (busy()) return ENAGA_FILE_BUSY;
    total_ = written_ = 0;
    for (int i = 0; i < count_; i++) total_ += jobs_[i].last - jobs_[i].first;
    result_ = ENAGA_FILE_OK;
    finished_ = false;
    file_ = 0;
    open_next();
    return ENAGA_FILE_OK;
}

void Saver::cancel() {
    if (busy()) out_.close();   // the write pending ends ENAGA_FILE_CANCELLED, and with it the run
}

void Saver::open_next() {
    if (file_ >= count_) return end(ENAGA_FILE_OK);
    const Job &job = jobs_[file_];
    int32_t r = out_.open(job.path, ENAGA_FILE_WRITE);
    if (r < 0) return end(r);
    const enaga::wav::Format f = wav_format(job.frames, job.format);
    enaga::wav::header(buffer_, f, (job.last - job.first) * f.frame_bytes());
    at_ = job.first;
    pending_ = enaga::wav::Writer::header_bytes;
    r = out_.write<&Saver::written>(buffer_, pending_, this);
    if (r < 0) end(r);
}

void Saver::write_next() {
    const Job &job = jobs_[file_];
    const enaga::wav::Format f = wav_format(job.frames, job.format);
    const int channels = job.frames.channels;
    const uint32_t n = job.last - at_ < chunk_frames ? job.last - at_ : chunk_frames;
    const float *in = job.frames.data + at_ * uint32_t(channels);
    if (job.format.mono && channels == 2) {
        for (uint32_t i = 0; i < n; i++) mono_[i] = 0.5f * (in[2 * i] + in[2 * i + 1]);
        in = mono_;
    }
    enaga_float_to_pcm(in, buffer_, enaga_pcm_format(f.encoding, f.bits), int(n * f.channels));
    at_ += n;
    written_ += n;
    pending_ = n * f.frame_bytes();
    int32_t r = out_.write<&Saver::written>(buffer_, pending_, this);
    if (r < 0) end(r);
}

void Saver::written(int32_t result) {
    if (result < 0) return end(result);
    if (uint32_t(result) < pending_) return end(ENAGA_FILE_FULL);
    if (at_ < jobs_[file_].last) return write_next();
    int32_t r = out_.close();
    if (r < 0) return end(r);
    file_++;
    open_next();
}

void Saver::end(int32_t result) {
    out_.close();
    result_ = result;
    file_ = -1;
    count_ = 0;
    finished_ = true;
}

}  // namespace chop
