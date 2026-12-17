// Chop's preview (preview.cpp): the sample as it would be saved, heard before saving.
#include <enaga/testing.hpp>

#include "../preview.hpp"

using namespace enaga::testing;

namespace {

// Runs left and right through the preview a block at a time.
void run(chop::Preview &p, Buffer &left, Buffer &right) {
    for (size_t at = 0; at < left.size(); at += ENAGA_BLOCK_FRAMES)
        p.process(&left[at], &right[at], int(std::min<size_t>(ENAGA_BLOCK_FRAMES, left.size() - at)));
}

chop::SaveFormat format(uint16_t bits, chop::Channels channels, uint32_t rate) {
    chop::SaveFormat f;
    f.encoding = bits == 32 ? enaga::wav::floating : enaga::wav::pcm;
    f.bits = bits;
    f.channels = channels;
    f.rate = rate;
    return f;
}

}  // namespace

int main() {
    Checks c;
    {
        chop::Preview p;
        c.check("set", p.set(format(32, chop::stereo, 48000), 2.0f));
        Buffer l(64, 0.25f), r(64, -0.1f);
        run(p, l, r);
        c.check("gain, nothing else", l[10] == 0.5f && r[10] == -0.2f && p.delay() == 0);
        p.set(format(8, chop::stereo, 48000), 1.0f);
        Buffer l8(64, 0.3f), r8(64, 1.0f);
        run(p, l8, r8);
        c.near("8 bits", l8[0], 38.0 / 128.0, 1e-7);
        c.near("8 bits clip as a file", r8[0], 127.0 / 128.0, 1e-7);
        p.set(format(32, chop::mono, 48000), 1.0f);
        Buffer lm(64, 1.0f), rm(64, 0.0f);
        run(p, lm, rm);
        c.check("mono on both sides", lm[5] == 0.5f && rm[5] == 0.5f);
        p.set(format(32, chop::right, 48000), 1.0f);
        Buffer lr(64, 1.0f), rr(64, 0.25f);
        run(p, lr, rr);
        c.check("right on both sides", lr[5] == 0.25f && rr[5] == 0.25f);
    }
    {
        chop::Preview p;
        c.check("a new rate", p.set(format(32, chop::stereo, 22050), 1.0f));
        c.check("another waits for audio", !p.set(format(32, chop::stereo, 16000), 1.0f));
        Buffer l = sine(1000.0f, frames(1.0), 0.5f), r = sine(15000.0f, frames(1.0), 0.5f);
        run(p, l, r);
        c.check("then it is taken", p.set(format(32, chop::stereo, 22050), 1.0f));
        const size_t delay = p.delay();
        c.check("a delay", delay > 0 && delay < chop::Preview::fifo_frames);
        Buffer middle = slice(l, 4800, l.size() - 4800);
        c.near("1 kHz passes at 22.05 kHz", peak(middle), 0.5, 0.01);
        c.near("in tune", frequency(middle), 1000.0, 1.0);
        c.below("15 kHz is gone at 22.05 kHz", peak(slice(r, 4800, r.size() - 4800)), 0.005);
        Buffer in = sine(1000.0f, frames(1.0), 0.5f);   // the same tone, `delay` frames later
        double worst = 0;
        for (size_t i = 4800; i + 4800 < l.size(); i++) worst = std::max(worst, std::fabs(double(l[i]) - in[i - delay]));
        c.below("the delay is as said", worst, 0.02);
        p.restart();
        Buffer l2(64, 0.5f), r2(64, 0.5f);
        run(p, l2, r2);
        c.check("restarted: silence for the delay", l2[0] == 0.0f && r2[63] == 0.0f);
    }
    for (uint32_t rate : {44100u, 32000u, 24000u, 16000u, 11025u, 8000u}) {   // every rate, a tone under its top
        chop::Preview p;
        p.set(format(32, chop::mono, rate), 1.0f);
        Buffer l = sine(440.0f, frames(1.0), 0.5f), r = l;
        run(p, l, r);
        const size_t delay = p.delay();
        Buffer in = sine(440.0f, frames(1.0), 0.5f);
        double worst = 0;
        for (size_t i = 4800; i + 4800 < l.size(); i++) worst = std::max(worst, std::fabs(double(l[i]) - in[i - delay]));
        char what[64];
        std::snprintf(what, sizeof what, "%u Hz: the tone, %zu frames later", unsigned(rate), delay);
        c.below(what, worst, 0.02);
    }
    return c.finish();
}
