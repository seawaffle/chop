// Chop's editing (edit.cpp) and saving (saver.cpp), on the PC: enaga test ~/workspace/chop
#include <enaga/testing.hpp>
#include <enaga/wav.hpp>

#include "../edit.hpp"
#include "../saver.hpp"

using namespace enaga::testing;

namespace {

void markers(Checks &c) {
    chop::Edit e;
    e.reset(1000);
    c.check("starts whole", e.start() == 0 && e.end() == 1000 && e.slices() == 1);
    c.check("add", e.add(500) && e.add(200) && e.add(800));
    c.check("sorted", e.marker(0) == 200 && e.marker(1) == 500 && e.marker(2) == 800);
    c.check("no twice", !e.add(500));
    c.check("not at the start", !e.add(0));
    uint32_t first, last;
    e.slice(0, first, last);
    c.check("slice 0", first == 0 && last == 200);
    e.slice(3, first, last);
    c.check("last slice", first == 800 && last == 1000);
    c.check("slice at", e.slice_at(499) == 1 && e.slice_at(500) == 2 && e.slice_at(5) == 0);
    c.check("nearest", e.nearest(560) == 1 && e.nearest(990) == 2);
    c.check("move kept between neighbours", e.move(1, 100) == 201 && e.move(1, 900) == 799);
    e.move(1, 500);
    e.set_start(300);
    c.check("start drops a marker", e.markers() == 2 && e.marker(0) == 500);
    e.set_end(600);
    c.check("end drops a marker", e.markers() == 1 && e.end() == 600);
    e.remove(0);
    c.check("remove", e.markers() == 0);
    e.set_end(5000);
    c.check("end inside the sample", e.end() == 1000);

    e.reset(1600);
    e.even(4);
    c.check("even", e.markers() == 3 && e.marker(0) == 400 && e.marker(1) == 800 && e.marker(2) == 1200);
    e.even(200);
    c.check("even at most max_slices", e.slices() == chop::max_slices);
    e.even(1);
    c.check("one slice", e.markers() == 0);
}

// Hits (a decaying burst) at the frames given, over quiet noise.
std::vector<float> hits(size_t frames, const std::vector<size_t> &at, const std::vector<float> &height, int channels) {
    Buffer n = noise(frames, 0.001f);
    std::vector<float> out(frames * channels);
    for (size_t i = 0; i < frames; i++)
        for (int ch = 0; ch < channels; ch++) out[i * channels + ch] = n[i];
    Buffer burst = noise(4800, 1.0f, 7);
    for (size_t h = 0; h < at.size(); h++)
        for (size_t i = 0; i < 4800 && at[h] + i < frames; i++)
            for (int ch = 0; ch < channels; ch++)
                out[(at[h] + i) * channels + ch] += height[h] * burst[i] * std::exp(-float(i) / 800.0f);
    return out;
}

void transients(Checks &c) {
    const size_t frames = 48000 * 2;
    std::vector<size_t> at = {12000, 30000, 51000, 70000};
    auto data = hits(frames, at, {0.8f, 0.5f, 0.7f, 0.3f}, 2);
    chop::Frames f{data.data(), uint32_t(frames), 2};
    chop::Edit e;
    e.reset(uint32_t(frames));
    int found = e.detect(f, 5);
    c.check("four found", found == 4);
    for (int i = 0; i < found && i < 4; i++)   // within a block before the hit
        c.check("found where hit", e.marker(i) <= at[i] && at[i] - e.marker(i) < 256);
    e.reset(uint32_t(frames));
    std::vector<size_t> loud_soft = {12000, 30000};
    auto quiet = hits(frames, loud_soft, {0.8f, 0.02f}, 1);
    chop::Frames q{quiet.data(), uint32_t(frames), 1};
    int strict = e.detect(q, 1), loose = e.detect(q, 10);
    c.check("sensitivity", strict >= 1 && loose >= strict);

    // More than fit: the strongest kept.
    std::vector<size_t> many;
    std::vector<float> heights;
    const int n = chop::max_markers + 9;
    for (int i = 0; i < n; i++) { many.push_back(4800 + 9600 * size_t(i)); heights.push_back(i == n - 1 ? 0.9f : 0.2f + 0.005f * float(i)); }
    const size_t length = 9600 * size_t(n + 1);
    auto lots = hits(length, many, heights, 1);
    chop::Frames l{lots.data(), uint32_t(length), 1};
    e.reset(l.count);
    c.check("full", e.detect(l, 10) == chop::max_markers);
    c.check("the loudest is one", e.marker(chop::max_markers - 1) <= many[n - 1] && many[n - 1] - e.marker(chop::max_markers - 1) < 256);

    chop::Frames silent{quiet.data(), 1000, 1};
    e.reset(1000);
    c.check("too short", e.detect(silent, 5) == 0);
}

void normalise(Checks &c) {
    std::vector<float> d = {0.1f, -0.25f, 0.2f, 0.05f};
    chop::Frames f{d.data(), 2, 2};
    c.near("peak", chop::peak(f, 0, 2), 0.25, 1e-9);
    chop::scale(d.data(), 2, 1, 2, 2.0f);
    c.check("scaled a frame", d[0] == 0.1f && d[2] == 0.4f && d[3] == 0.1f);
}

std::vector<float> read_back(Checks &c, const std::string &path, enaga::wav::Format &format) {
    auto bytes = card_contents(path);
    std::vector<float> out;
    if (!c.check(("written: " + path).c_str(), bytes.has_value())) return out;
    if (!c.check("a WAV", enaga::wav::parse(bytes->data(), uint32_t(bytes->size()), format))) return out;
    const int pcm = enaga_pcm_format(format.encoding, format.bits);
    const uint32_t n = format.data_bytes / enaga_pcm_bytes(pcm);
    c.check("the size in the header", format.data_offset + format.data_bytes == bytes->size());
    out.resize(n);
    enaga_pcm_to_float(bytes->data() + format.data_offset, pcm, 1, out.data(), int(n));
    return out;
}

void saving(Checks &c) {
    insert_card();
    const uint32_t frames = 10000;   // over two chunks
    std::vector<float> d(frames * 2);
    for (uint32_t i = 0; i < frames; i++) { d[2 * i] = float(i % 100) / 200.0f; d[2 * i + 1] = -0.25f; }
    chop::Frames f{d.data(), frames, 2};
    chop::Saver s;
    chop::SaveFormat stereo24;
    c.check("queued", s.add("/SAMPLES/A.WAV", f, 100, 9100, stereo24));
    chop::SaveFormat mono16{enaga::wav::pcm, 16, chop::mono};
    c.check("queued 2", s.add("/SAMPLES/B.WAV", f, 0, 10, mono16));
    c.check("started", s.start() == ENAGA_FILE_OK && s.busy());
    run_files();
    c.check("finished", !s.busy() && s.take_finished() && s.result() == ENAGA_FILE_OK && !s.take_finished());
    c.near("progress", s.progress(), 1.0, 1e-9);
    enaga::wav::Format w;
    auto a = read_back(c, "/SAMPLES/A.WAV", w);
    c.check("24-bit stereo", w.bits == 24 && w.channels == 2 && w.rate == 48000 && a.size() == 9000 * 2);
    if (a.size() == 18000) c.near("frames from 100", a[2 * 150], 50.0 / 200.0, 1e-6);
    auto b = read_back(c, "/SAMPLES/B.WAV", w);
    c.check("16-bit mono", w.bits == 16 && w.channels == 1 && b.size() == 10);
    if (b.size() == 10) c.near("averaged", b[4], 0.5 * (4.0 / 200.0 - 0.25), 1e-4);

    c.check("not allowed", s.add("/ENAGA/APPS/X.WAV", f, 0, 10, mono16) && s.start() == ENAGA_FILE_OK);
    run_files();
    c.check("denied", s.take_finished() && s.result() == ENAGA_FILE_DENIED && !s.busy());

    // Channels, 8-bit, and a lower rate.
    chop::SaveFormat right8{enaga::wav::pcm, 8, chop::right};
    chop::SaveFormat left22{enaga::wav::floating, 32, chop::left, 22050};
    const uint32_t long_frames = 48000;   // a second of a 1 kHz sine on the left, silence on the right
    std::vector<float> tone(long_frames * 2);
    for (uint32_t i = 0; i < long_frames; i++) { tone[2 * i] = 0.5f * std::sin(6.2831853f * 1000.0f * float(i) / 48000.0f); tone[2 * i + 1] = 0.0f; }
    chop::Frames t{tone.data(), long_frames, 2};
    s.add("/SAMPLES/R8.WAV", f, 0, 10, right8);
    s.add("/SAMPLES/L22.WAV", t, 0, long_frames, left22);
    std::vector<float> one = {0.5f, -0.5f, 0.25f};
    chop::Frames m{one.data(), 3, 1};
    s.add("/SAMPLES/M.WAV", m, 0, 3, stereo24);
    s.start();
    run_files();
    c.check("formats written", s.take_finished() && s.result() == ENAGA_FILE_OK);
    auto r8 = read_back(c, "/SAMPLES/R8.WAV", w);
    c.check("8-bit right", w.bits == 8 && w.channels == 1 && r8.size() == 10);
    if (r8.size() == 10) c.near("the right channel", r8[3], -0.25, 1.0 / 128);
    auto l22 = read_back(c, "/SAMPLES/L22.WAV", w);
    c.check("22.05 kHz", w.rate == 22050 && w.channels == 1 && l22.size() == chop::frames_at(long_frames, 22050) &&
                             l22.size() == 22050);
    if (l22.size() == 22050) {
        Buffer middle(l22.begin() + 2000, l22.end() - 2000);
        c.near("the tone's level", peak(middle), 0.5, 0.01);
        c.near("the tone's pitch", frequency(middle) * 22050.0 / 48000.0, 1000.0, 5.0);
    }
    auto mm = read_back(c, "/SAMPLES/M.WAV", w);
    c.check("mono stays mono", w.channels == 1 && mm.size() == 3);

    s.add("/SAMPLES/C.WAV", f, 0, frames, stereo24);
    s.start();
    run_files(1);
    s.cancel();
    run_files();
    c.check("cancelled", s.take_finished() && s.result() == ENAGA_FILE_CANCELLED);
}

}  // namespace

int main() {
    Checks c;
    markers(c);
    transients(c);
    normalise(c);
    saving(c);
    return c.finish();
}
