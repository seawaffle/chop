// Hearing a sample as it would be saved, before saving: in audio(), the voice's left and right get the gain not
// yet applied, the channels chosen (mono, left or right on both sides), and, at a lower rate, a conversion down
// to that rate and back up to 48 kHz with enaga::dsp's converter (the saver's), the bits rounded in between as
// the file would hold them. At 48 kHz the bits are rounded directly.
//
// The main context sets what to hear (set(), which makes a new rate's filters); audio() runs it on the voice
// (process()) and starts it afresh with each new playing (restart()). A new rate's filters are made in the chain
// audio is not using, then handed over: set() makes nothing more until audio has taken the last.
#pragma once
#include <enaga/dsp.hpp>

#include <cstdint>

#include "saver.hpp"

namespace chop {

class Preview {
public:
    static constexpr uint32_t fifo_frames = 1024;   // a power of two: the converted frames waiting to be heard

    // Main context. False if a new rate must wait for audio to take the one before (try again later).
    bool set(const SaveFormat &format, float gain);
    // Audio: from the start of a sound (the converters emptied, their delay filled with silence).
    void restart();
    // Audio: left and right, n frames (at most ENAGA_BLOCK_FRAMES), changed in place.
    void process(float *left, float *right, int n);
    // The delay added at the current rate, in frames at 48 kHz.
    uint32_t delay() const { return delay_for(chains_[active_].rate); }

private:
    struct Chain {
        uint32_t rate = ENAGA_SAMPLE_RATE;
        enaga::dsp::Resampler down[2], up[2];
    };
    static uint32_t delay_for(uint32_t rate);
    void round(float *x, int n) const;
    void convert(Chain &chain, int c, const float *in, int n);

    Chain chains_[2];
    // Written by the main context, read by audio.
    volatile uint32_t active_ = 0;
    volatile float gain_ = 1.0f;
    volatile uint32_t bits_ = 32, encoding_ = 3, channels_ = stereo;
    // Written by audio.
    volatile uint32_t taken_ = 0;                    // the chain audio uses (set() waits for it to be active_)
    // Audio's own.
    uint32_t used_ = 0;                              // the chain the converters were last started for
    float fifo_[2][fifo_frames] = {};
    uint32_t read_[2] = {}, write_[2] = {};
    bool fresh_ = true;
};

}  // namespace chop
