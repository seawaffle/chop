#include "saver.hpp"

#include <enaga/ui.hpp>

namespace chop {

uint32_t frames_at(uint32_t frames, uint32_t rate) {
    return uint32_t((uint64_t(frames) * rate + ENAGA_SAMPLE_RATE - 1) / ENAGA_SAMPLE_RATE);
}

enaga::wav::Format Saver::wav_format(const Job &job) const {
    enaga::wav::Format f;
    f.encoding = job.format.encoding;
    f.bits = job.format.bits;
    f.channels = uint16_t(job.frames.channels == 2 && job.format.channels == stereo ? 2 : 1);
    f.rate = job.format.rate;
    return f;
}

bool Saver::add(const char *path, const Frames &frames, uint32_t first, uint32_t last, const SaveFormat &format) {
    if (busy() || count_ == max_files || last <= first) return false;
    Job &job = jobs_[count_++];
    enaga::ui::detail::copy(job.path, path_bytes, path);
    job.frames = frames;
    job.first = first;
    job.last = last;
    job.format = format;
    if (job.format.rate == 0 || job.format.rate > ENAGA_SAMPLE_RATE) job.format.rate = ENAGA_SAMPLE_RATE;
    return true;
}

int32_t Saver::start() {
    if (busy()) return ENAGA_FILE_BUSY;
    total_ = read_ = 0;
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
    const enaga::wav::Format f = wav_format(job);
    if (f.rate != ENAGA_SAMPLE_RATE) {
        resampler_[0].init(ENAGA_SAMPLE_RATE, f.rate);
        resampler_[1].init(resampler_[0]);
    }
    at_ = job.first;
    made_ = 0;
    wanted_ = frames_at(job.last - job.first, f.rate);
    enaga::wav::header(buffer_, f, wanted_ * f.frame_bytes());
    pending_ = enaga::wav::Writer::header_bytes;
    r = out_.write<&Saver::written>(buffer_, pending_, this);
    if (r < 0) end(r);
}

// A chunk: the channels taken out of the frames, converted to the file's rate (fed silence after the last frame,
// for the converter's last outputs), interleaved again and written in the file's format.
void Saver::write_next() {
    const Job &job = jobs_[file_];
    const enaga::wav::Format f = wav_format(job);
    const int from = job.frames.channels, to = f.channels;
    const uint32_t n = job.last - at_ < chunk_frames ? job.last - at_ : (at_ < job.last ? chunk_frames : 0);
    const float *in = job.frames.data + at_ * uint32_t(from);
    for (uint32_t i = 0; i < n; i++) {
        if (from == 1) { in_[0][i] = in[i]; continue; }
        const float l = in[2 * i], r = in[2 * i + 1];
        switch (job.format.channels) {
        case stereo: in_[0][i] = l; in_[1][i] = r; break;
        case mono: in_[0][i] = 0.5f * (l + r); break;
        case left: in_[0][i] = l; break;
        case right: in_[0][i] = r; break;
        }
    }
    at_ += n;
    read_ += n;
    uint32_t made = 0;
    if (f.rate == ENAGA_SAMPLE_RATE) {
        for (int c = 0; c < to; c++) for (uint32_t i = 0; i < n; i++) made_by_[c][i] = in_[c][i];
        made = n;
    } else {
        const int feed = n ? int(n) : ENAGA_RESAMPLE_TAPS / 2;   // past the end: silence
        if (!n) for (int c = 0; c < to; c++) for (int i = 0; i < feed; i++) in_[c][i] = 0.0f;
        for (int c = 0; c < to; c++) {
            int used = 0;
            made = uint32_t(resampler_[c].process(in_[c], feed, made_by_[c], int(room), used));
        }
    }
    if (made > wanted_ - made_) made = wanted_ - made_;
    for (int c = 0; c < to; c++) for (uint32_t i = 0; i < made; i++) frames_[i * uint32_t(to) + uint32_t(c)] = made_by_[c][i];
    enaga_float_to_pcm(frames_, buffer_, enaga_pcm_format(f.encoding, f.bits), int(made * uint32_t(to)));
    made_ += made;
    pending_ = made * f.frame_bytes();
    if (!pending_) return written(0);   // nothing yet (the converter's first chunk can be short): on
    int32_t r = out_.write<&Saver::written>(buffer_, pending_, this);
    if (r < 0) end(r);
}

void Saver::written(int32_t result) {
    if (result < 0) return end(result);
    if (uint32_t(result) < pending_) return end(ENAGA_FILE_FULL);
    if (made_ < wanted_) {
        if (at_ >= jobs_[file_].last && jobs_[file_].format.rate == ENAGA_SAMPLE_RATE) return end(ENAGA_FILE_CARD_ERROR);
        return write_next();
    }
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
