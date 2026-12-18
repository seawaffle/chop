// Chop: records takes, trims them, slices them and chops the slices into files, and looks after the samples on
// the card. Four pages, the selection buttons between them:
//
//   REC      OK arms a take (or starts it, with the trigger off) and stops it; A trigger level, B monitor, C
//            format, D channels (stereo, mono, left, right). The take goes to /RECORD/TAKEnnn.WAV and opens on TRIM.
//   TRIM     A start, B end, C zoom. OK plays the trimmed part; F2 saves it as PROCESS says (a name, then the file
//            in the sample's folder, or /SAMPLES) and opens what it saved.
//   PROCESS  A gain (OK applies it to the trimmed part), F2 normalises it, F3 plays it; B rate, C bits and D
//            channels are what saving and chopping write. Played here, the sample is heard as it would be saved,
//            the gain not yet applied included (preview.cpp).
//   SLICE    A cursor, B zoom, C how many even slices, D how readily transients count; VALUE moves the marker
//            nearest the cursor. Pads play the slices (the cursor goes to the slice). OK plays the slice at the
//            cursor; F2 adds a marker there, F3 takes the nearest away; F4 slices evenly, F5 at the transients, F6
//            clears; F7 chops: each slice to /SAMPLES/<name>/<name>-01.WAV and on, as PROCESS says.
//   FILES    The card's WAV files: OK opens one (or goes into a folder), LEFT goes up, RIGHT in; F2 renames what is
//            under the cursor, F3 moves it (F3 again in the folder it goes to), F4 deletes it.
//
// The sample is kept in memory as float at 48 kHz (wav::Loader converts it), so editing is immediate; the card is
// written in the background (saver.cpp), a chunk at a time. The audio context plays one voice from the sample and
// records; the main context asks it to start or stop the voice through the words at the end, and opens another
// sample only once the audio has let go of the one before.
#include <enaga/app.hpp>
#include <enaga/dsp.hpp>
#include <enaga/files.hpp>
#include <enaga/ui.hpp>
#include <enaga/wav.hpp>

#include <cstdint>

#include "edit.hpp"
#include "preview.hpp"
#include "saver.hpp"

namespace {

using enaga::ui::Action;
using enaga::ui::Line;
namespace ui = enaga::ui;

constexpr uint32_t kRate = ENAGA_SAMPLE_RATE;
constexpr uint32_t kRingBytes = 1u << 18;      // the recording's ring: 0.9 s of 24-bit stereo
constexpr uint32_t kPreroll = 2048;            // frames kept from before the trigger: 43 ms
constexpr int kTriggerOff = -51;               // dB: below the meters' -48 dB floor
constexpr int kPathBytes = 256;
constexpr int kWaveY = 13, kWaveH = 60;
constexpr int kPads = 15;                       // the slices the pads play at a time: a bank (the octave keys move it)

enum Page { kRec, kTrim, kProcess, kSlice, kFiles, kPages };
const char *const kPageNames[kPages] = {"REC", "TRIM", "PROCESS", "SLICE", "FILES"};

const uint32_t kRates[] = {48000, 44100, 32000, 24000, 22050, 16000, 11025, 8000};
constexpr int kRateCount = sizeof kRates / sizeof kRates[0];
const char *const kBits[] = {"8-BIT", "16-BIT", "24-BIT", "FLOAT"};
const char *const kChannels[] = {"STEREO", "MONO", "LEFT", "RIGHT"};
const char *const kRecFormats[] = {"16-BIT", "24-BIT", "FLOAT"};
constexpr int kGainMax = 48;                   // in half dB: +-24 dB

// "/A/B.WAV" -> "/A"; "/B.WAV" -> "/".
void folder_of(const char *path, char *out) {
    int slash = 0;
    for (int i = 0; path[i]; i++) if (path[i] == '/') slash = i;
    ui::detail::copy(out, slash ? slash + 1 : 2, path);
}
const char *base_of(const char *path) {
    const char *b = path;
    for (const char *p = path; *p; p++) if (*p == '/') b = p + 1;
    return b;
}
// The name without its extension, as TextEntry takes it.
void stem(const char *name, char *out, int size) {
    ui::detail::copy(out, size, name);
    for (int i = ui::detail::length(out) - 1; i > 0; i--)
        if (out[i] == '.') { out[i] = 0; break; }
}
bool same(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
// True if path is folder or inside it.
bool within(const char *path, const char *folder) {
    while (*folder && *path == *folder) { path++; folder++; }
    return !*folder && (*path == 0 || *path == '/');
}
void append(char *out, const char *more) {
    int n = ui::detail::length(out);
    for (const char *p = more; *p && n < kPathBytes - 1; p++) out[n++] = *p;
    out[n] = 0;
}
void join(char *out, const char *folder, const char *name) {
    ui::detail::copy(out, kPathBytes, folder);
    int n = ui::detail::length(out);
    if (n == 0 || out[n - 1] != '/') append(out, "/");
    append(out, name);
}
// "M:SS.mmm" for a frame count.
void add_time(Line &line, uint32_t frames) {
    uint32_t ms = uint32_t(uint64_t(frames) * 1000 / kRate);
    line.number(int(ms / 60000)).add(':').number(int(ms / 1000 % 60), 2, '0').add('.').number(int(ms % 1000), 3, '0');
}
int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

}  // namespace

class Chop : public enaga::App {
public:
    bool init() override {
        ring_ = new uint8_t[kRingBytes];
        browser_.open("/SAMPLES", ".WAV");
        return true;
    }

    void stop() override {
        finish_take();
        saver_.cancel();
    }

    // ---- events ----

    void on_key(int key, bool down) override {
        if (dialog_.active()) {
            Action a = dialog_.key(key, down);
            if (a == Action::yes) answered();
            if (a == Action::yes || a == Action::no) asking_ = kNothing;
            return;
        }
        if (entry_.active()) {
            Action a = entry_.key(key, down);
            if (a == Action::chosen) named();
            if (a == Action::no) asking_ = kNothing;
            return;
        }
        if (down && (key == ENAGA_KEY_SELECT_LEFT || key == ENAGA_KEY_SELECT_RIGHT)) {
            page_ = (page_ + (key == ENAGA_KEY_SELECT_RIGHT ? 1 : kPages - 1)) % kPages;
            if (cursor_ < edit_.start() || cursor_ >= edit_.end()) cursor_ = edit_.start();   // the trim moved
            return;
        }
        if (down && (key == ENAGA_KEY_OCTAVE_LEFT || key == ENAGA_KEY_OCTAVE_RIGHT) && ready()) {
            bank_ = clamp(bank() + (key == ENAGA_KEY_OCTAVE_RIGHT ? 1 : -1), 0, last_bank());
            int first = bank_ * kPads + 1, last = first + kPads - 1;
            notice_.show(Line("PADS ").number(first).add('-').number(last < edit_.slices() ? last : edit_.slices()));
            return;
        }
        if (page_ == kFiles) return files_key(key, down);
        if (!down) return;
        if (page_ == kRec) rec_key(key);
        if (page_ == kTrim) trim_key(key);
        if (page_ == kProcess) process_key(key);
        if (page_ == kSlice) slice_key(key);
    }

    void on_encoder(int encoder, int delta) override {
        if (dialog_.active()) return;
        if (entry_.active()) { entry_.encoder(encoder, delta); return; }
        if (page_ == kRec) {
            if (encoder == 0) {
                threshold_ = clamp(threshold_ + delta * 3, kTriggerOff, 0);
                trigger_ = enaga::dsp::db_to_gain(float(threshold_));
            }
            if (encoder == 1) monitor_ = uint32_t(clamp(int(monitor_) + delta * 5, 0, 100));
            if (encoder == 2 && !take_.is_open()) rec_format_ = clamp(rec_format_ + delta, 0, 2);
            if (encoder == 3 && !take_.is_open()) rec_channels_ = clamp(rec_channels_ + delta, 0, 3);
        } else if (page_ == kFiles) {
            browser_.encoder(encoder, delta);
        } else if (ready() && page_ == kTrim) {
            if (encoder == 0) { edit_.set_start(step(edit_.start(), delta)); focus_ = edit_.start(); follow(focus_); }
            if (encoder == 1) { edit_.set_end(step(edit_.end(), delta)); focus_ = edit_.end() - 1; follow(focus_); }
            if (encoder == 2) wave_.zoom(delta, focus_);
            if (encoder <= 1) peak_known_ = false;
        } else if (ready() && page_ == kProcess) {
            if (encoder == 0) gain_ = clamp(gain_ + delta, -kGainMax, kGainMax);
            if (encoder == 1) rate_ = clamp(rate_ + delta, 0, kRateCount - 1);
            if (encoder == 2) bits_ = clamp(bits_ + delta, 0, 3);
            if (encoder == 3) channels_ = clamp(channels_ + delta, 0, 3);
        } else if (ready() && page_ == kSlice) {
            if (encoder == 0) {
                uint32_t to = step(cursor_, delta);
                cursor_ = to < edit_.start() ? edit_.start() : to >= edit_.end() ? edit_.end() - 1 : to;
                follow(cursor_);
            }
            if (encoder == 1) wave_.zoom(delta, cursor_);
            if (encoder == 2) even_ = clamp(even_ + delta, 2, chop::max_slices);
            if (encoder == 3) sensitivity_ = clamp(sensitivity_ + delta, 1, 10);
            if (encoder == 4) {
                int i = edit_.nearest(cursor_);
                if (i >= 0) { cursor_ = edit_.move(i, step(edit_.marker(i), delta)); follow(cursor_); }
            }
        }
    }

    void on_pad_press(int pad, int) override {
        int slice = bank() * kPads + pad;
        if (!ready() || slice >= edit_.slices()) return;
        uint32_t first, last;
        edit_.slice(slice, first, last);
        if (page_ == kSlice) { cursor_ = first; follow(cursor_); }
        play(first, last);
    }

    // ---- the main loop ----

    void update(uint32_t ms) override {
        bank_ = bank();                                   // fewer slices now: the pads' bank goes with them
        for (int c = 0; c < 2; c++) {                     // each block's peak, held for a second as a mark
            float level = block_peak_[c];
            level_[c] = level;
            if (level >= hold_[c] || ms - hold_since_[c] > 1000) { hold_[c] = level; hold_since_[c] = ms; }
        }
        if (take_.is_open() && take_.status().state < 0) {   // the card filled up or failed: keep what there is
            int32_t error = take_.status().state;
            finish_take();
            notice_.show(enaga::files::error_name(error));
        }
        // A sample to open, once the audio has let go of the one before.
        if (open_next_[0] && !loader_.busy() && !saver_.busy() && heard_ == asked_ && !voice_on_) {
            ui::detail::copy(path_, kPathBytes, open_next_);
            open_next_[0] = 0;
            wave_.set(nullptr, 0);
            edit_.reset(0);
            int32_t r = loader_.load<&Chop::loaded>(path_, sample_, this);
            if (r < 0) { notice_.show(enaga::files::error_name(r)); path_[0] = 0; }
        }
        if (saver_.take_finished()) saved();
        // On PROCESS the voice is heard as it would be saved (a new rate's filters may wait a pass).
        if (page_ == kProcess && sample_.frames()) preview_.set(save_format(), gain());
        previewing_ = page_ == kProcess;
    }

    void audio(const float *in, float *out, uint32_t frames) override {
        float peak[2] = {0.0f, 0.0f};
        const float monitor = float(monitor_) * 0.01f;
        for (uint32_t i = 0; i < 2 * frames; i++) {
            float a = in[i] < 0.0f ? -in[i] : in[i];
            if (a > peak[i & 1]) peak[i & 1] = a;
            out[i] = in[i] * monitor;
        }
        block_peak_[0] = peak[0];
        block_peak_[1] = peak[1];
        record(in, frames, peak[0] > peak[1] ? peak[0] : peak[1]);

        if (asked_ != heard_) {                           // the main context asked for the voice to start or stop
            if (play_last_ > play_first_) voice_.start(sample_, play_first_, play_last_); else voice_.stop();
            preview_.restart();
            heard_ = asked_;
        }
        if (voice_.active()) {
            float left[ENAGA_BLOCK_FRAMES], right[ENAGA_BLOCK_FRAMES];
            for (uint32_t done = 0; done < frames;) {
                int n = int(frames - done < ENAGA_BLOCK_FRAMES ? frames - done : ENAGA_BLOCK_FRAMES);
                for (int i = 0; i < n; i++) left[i] = right[i] = 0.0f;
                voice_.render_add(left, right, n, 1.0f, 1.0f, 1.0f);
                if (previewing_) preview_.process(left, right, n);
                for (int i = 0; i < n; i++) {
                    out[2 * (done + uint32_t(i))] += left[i];
                    out[2 * (done + uint32_t(i)) + 1] += right[i];
                }
                done += uint32_t(n);
            }
            playhead_ = uint32_t(voice_.position());
        }
        voice_on_ = voice_.active();
    }

    // ---- the screen ----

    void draw(enaga::Canvas &canvas) override {
        canvas.clear();
        if (entry_.active()) { entry_.draw(canvas); return; }
        Line right;
        if (take_.is_open()) right.add(state_ == kRecording ? "REC" : "ARMED");
        else if (loader_.busy()) right.add("LOADING");
        else if (saver_.busy()) right.add("SAVING ").number(int(saver_.progress() * 100.0f)).add('%');
        else if (path_[0]) right.add(base_of(path_));
        ui::status_line(canvas, kPageNames[page_], right);
        if (page_ == kRec) draw_rec(canvas);
        if (page_ == kTrim) draw_trim(canvas);
        if (page_ == kProcess) draw_process(canvas);
        if (page_ == kSlice) draw_slice(canvas);
        if (page_ == kFiles) draw_files(canvas);
        notice_.draw(canvas);
        dialog_.draw(canvas);
    }

private:
    enum State { kIdle, kArmed, kRecording };
    enum Asking { kNothing, kSaveAs, kChopAs, kRename, kReplaceSave, kReplaceChop, kDelete };

    bool ready() const { return !loader_.busy() && !saver_.busy() && sample_.frames() && !open_next_[0]; }
    chop::Frames frames() const { return {sample_.data(), sample_.frames(), int(sample_.channels())}; }

    // A frame moved by `delta` of the view's columns (a frame at least), kept in the sample.
    uint32_t step(uint32_t at, int delta) const {
        int64_t per = wave_.count() / ui::Waveform::max_width;
        int64_t to = int64_t(at) + int64_t(delta) * (per ? per : 1);
        int64_t last = int64_t(sample_.frames());
        return uint32_t(to < 0 ? 0 : to > last ? last : to);
    }
    // Scrolls the view to show `at`.
    void follow(uint32_t at) {
        if (at < wave_.first()) wave_.show(at, wave_.count());
        else if (at >= wave_.first() + wave_.count()) wave_.show(at - wave_.count() + 1, wave_.count());
    }

    void play(uint32_t first, uint32_t last) {
        play_first_ = first;
        play_last_ = last;
        asked_ = asked_ + 1;                             // last: audio() acts on it from here
    }
    void silence() { play(0, 0); }

    void open(const char *path) {
        silence();
        ui::detail::copy(open_next_, kPathBytes, path);   // update() opens it once the voice has stopped
    }
    void loaded(int32_t result) {
        if (result <= 0) {
            notice_.show(result < 0 ? enaga::files::error_name(result) : "EMPTY");
            path_[0] = 0;
            return;
        }
        edit_.reset(sample_.frames());
        wave_.set(sample_);
        cursor_ = focus_ = 0;
        peak_known_ = false;
    }

    // ---- REC ----

    void rec_key(int key) {
        if (key != ENAGA_KEY_OK) return;
        if (take_.is_open()) { finish_take(); return; }
        static const uint16_t kBits[3] = {16, 24, 32};   // kRecFormats'
        enaga::wav::Format format;
        format.encoding = rec_format_ == 2 ? enaga::wav::floating : enaga::wav::pcm;
        format.bits = kBits[rec_format_];
        format.channels = rec_channels_ == chop::stereo ? 2 : 1;
        recording_channels_ = uint32_t(rec_channels_);
        enaga::files::make_folder("/RECORD");
        enaga::files::Info info;
        bool free = false;
        if (take_number_ > 999) take_number_ = 1;        // all used last time: look again, some may be gone
        while (!free && take_number_ <= 999) {           // the first free TAKEnnn.WAV; never one that's there
            Line name("TAKE");
            name.number(int(take_number_++), 3, '0').add(".WAV");
            join(take_path_, "/RECORD", name);
            free = enaga::files::info(take_path_, info) != ENAGA_FILE_OK;
        }
        if (!free) { notice_.show("ALL 999 TAKES USED"); return; }
        int32_t r = take_.create(take_path_, format, ring_, kRingBytes);
        if (r != ENAGA_FILE_OK) { notice_.show(enaga::files::error_name(r)); return; }
        preroll_frames_ = 0;
        state_ = threshold_ <= kTriggerOff ? kRecording : kArmed;   // last: audio() starts from here
        enaga::system::set_busy(true);
    }

    // In audio(): armed, it keeps the last kPreroll frames until the input reaches the trigger, then writes them
    // and carries on.
    void record(const float *in, uint32_t frames, float peak) {
        if (state_ == kArmed) {
            if (peak < trigger_) {
                for (uint32_t i = 0; i < frames; i++) {
                    preroll_[2 * preroll_at_] = in[2 * i];
                    preroll_[2 * preroll_at_ + 1] = in[2 * i + 1];
                    preroll_at_ = (preroll_at_ + 1) % kPreroll;
                }
                preroll_frames_ = preroll_frames_ + frames > kPreroll ? kPreroll : preroll_frames_ + frames;
                return;
            }
            uint32_t oldest = (preroll_at_ + kPreroll - preroll_frames_) % kPreroll;
            uint32_t first = kPreroll - oldest < preroll_frames_ ? kPreroll - oldest : preroll_frames_;
            put(preroll_ + 2 * oldest, first);
            put(preroll_, preroll_frames_ - first);
            state_ = kRecording;
        }
        if (state_ == kRecording) put(in, frames);
    }
    // In audio(): stereo frames to the take, as its channels are chosen.
    void put(const float *in, uint32_t frames) {
        const uint32_t channels = recording_channels_;
        if (channels == chop::stereo) { take_.write(in, frames); return; }
        float one[ENAGA_BLOCK_FRAMES];
        for (uint32_t done = 0; done < frames;) {
            uint32_t n = frames - done < ENAGA_BLOCK_FRAMES ? frames - done : ENAGA_BLOCK_FRAMES;
            const float *p = in + 2 * done;
            for (uint32_t i = 0; i < n; i++)
                one[i] = channels == chop::mono ? 0.5f * (p[2 * i] + p[2 * i + 1]) : p[2 * i + (channels == chop::right)];
            take_.write(one, n);
            done += n;
        }
    }

    void finish_take() {
        if (!take_.is_open()) return;
        bool any = state_ == kRecording;
        state_ = kIdle;                                  // first: audio() stops writing
        int32_t r = take_.close();
        enaga::system::set_busy(false);
        if (r != ENAGA_FILE_OK) { notice_.show(enaga::files::error_name(r)); return; }
        if (!any) { enaga::files::remove(take_path_); take_number_--; notice_.show("NOTHING RECORDED"); return; }
        notice_.show("SAVED");
        open(take_path_);
        page_ = kTrim;
    }

    void draw_rec(enaga::Canvas &canvas) {
        canvas.text(0, 16, take_.is_open() ? base_of(take_path_) : "OK: RECORD A TAKE", take_.is_open() ? 15 : 10);
        Line time;
        add_time(time, take_.frames());
        canvas.text(0, 28, time, state_ == kRecording ? 15 : 8);
        for (int c = 0; c < 2; c++) {
            canvas.text(0, 44 + 10 * c, c ? "R" : "L", 10);
            ui::meter(canvas, 10, 45 + 10 * c, 118, 5, ui::meter_db(level_[c]), ui::meter_db(hold_[c]));
        }
        if (threshold_ > kTriggerOff) {                  // the trigger's place on the meters
            int x = 10 + ui::detail::fraction(ui::meter_db(trigger_), 118);
            canvas.rect(x, 42, 1, 19, 15);
        }
        Line a("A TRIGGER ");
        if (threshold_ <= kTriggerOff) a.add("OFF"); else a.number(threshold_).add(" DB");
        canvas.text(0, 72, a, 10);
        Line b("B MONITOR ");
        if (monitor_) b.number(int(monitor_)).add('%'); else b.add("OFF");
        canvas.text(0, 82, b, 10);
        canvas.text(0, 92, Line("C ").add(kRecFormats[rec_format_]).add("  D ").add(kChannels[rec_channels_]),
                    take_.is_open() ? 5 : 10);
        if (take_.frames_lost()) canvas.text(0, 102, Line("LOST ").number(int(take_.frames_lost())).add(" FRAMES"));
        ui::hint_line(canvas, state_ == kArmed ? "WAITING  OK: STOP" : take_.is_open() ? "OK: STOP" : "OK: REC");
    }

    // ---- TRIM ----

    void trim_key(int key) {
        if (!ready()) return;
        if (key == ENAGA_KEY_OK) {
            if (voice_on_) silence(); else play(edit_.start(), edit_.end());
        }
        if (key == ENAGA_KEY_F2) {
            char name[ui::TextEntry::max_chars + 1];
            stem(path_[0] ? base_of(path_) : "SAMPLE", name, sizeof name);
            asking_ = kSaveAs;
            entry_.open("SAVE THE TRIM AS", name);
        }
    }

    void draw_wave(enaga::Canvas &canvas, bool slices) {
        if (!sample_.frames() || loader_.busy() || open_next_[0]) {
            if (loader_.busy() || open_next_[0]) {
                canvas.text(0, kWaveY + 20, "LOADING", 8);
                ui::bar(canvas, 0, kWaveY + 32, ui::screen_width, 2, int(loader_.progress() * 1000.0f), 0, 1000);
            } else {
                canvas.text(0, kWaveY + 20, "NO SAMPLE: OPEN ONE", 8);
                canvas.text(0, kWaveY + 30, "ON FILES, OR RECORD", 8);
            }
            return;
        }
        wave_.draw(canvas, 0, kWaveY, ui::screen_width, kWaveH, 9);
        // Outside the trim: a dark curtain.
        int s = column_or_edge(edit_.start()), e = column_or_edge(edit_.end());
        if (s > 0) canvas.rect(0, kWaveY, s, kWaveH, 1);
        if (e < ui::screen_width) canvas.rect(e, kWaveY, ui::screen_width - e, kWaveH, 1);
        wave_.mark(canvas, edit_.start(), 15);
        if (edit_.end() < sample_.frames()) wave_.mark(canvas, edit_.end(), 15);
        if (slices) {
            for (int i = 0; i < edit_.markers(); i++) wave_.mark(canvas, edit_.marker(i), 12);
            for (int i = 0; i < edit_.slices(); i++) {   // each slice's number at its top left, if it fits; bright
                                                         // where the pads play now (bank()), dim in other banks
                uint32_t first, last;
                edit_.slice(i, first, last);
                int from = column_or_edge(first), to = column_or_edge(last);
                Line n;
                n.number(i + 1);
                if (to - from >= 6 * n.length() + 3) {
                    canvas.rect(from + 1, kWaveY, 6 * n.length() + 1, 9, 0);
                    canvas.text(from + 2, kWaveY + 1, n, i / kPads == bank() ? 15 : 6);
                }
            }
            int c = wave_.column(cursor_);
            if (c >= 0) for (int y = kWaveY; y < kWaveY + kWaveH; y += 3) canvas.rect(c, y, 1, 2, 15);
        }
        if (voice_on_) wave_.mark(canvas, playhead_, 13);
        // Where the view is in the sample, along the bottom.
        int x = int(uint64_t(wave_.first()) * ui::screen_width / sample_.frames());
        int w = int(uint64_t(wave_.count()) * ui::screen_width / sample_.frames());
        canvas.rect(x, kWaveY + kWaveH + 1, w < 1 ? 1 : w, 1, 6);
    }
    // The column of `frame`, or 0 / the width when it is before / after the view.
    int column_or_edge(uint32_t frame) const {
        if (frame < wave_.first()) return 0;
        if (frame >= wave_.first() + wave_.count()) return ui::screen_width;
        return wave_.column(frame);
    }

    void draw_trim(enaga::Canvas &canvas) {
        draw_wave(canvas, false);
        if (!ready()) return;
        Line a("A START "), b("B END   "), len("LEN ");
        add_time(a, edit_.start());
        add_time(b, edit_.end());
        add_time(len, edit_.end() - edit_.start());
        canvas.text(0, 78, a, 10);
        canvas.text(0, 88, b, 10);
        canvas.text(0, 98, len, 8);
        ui::hint_line(canvas, "C:ZOOM OK:PLAY", 1);
        ui::hint_line(canvas, "F2:SAVE (AS PROCESS)");
    }

    // ---- PROCESS ----

    // Gain and normalising change the trimmed part in memory; the rate, bits and channels are how saving and
    // chopping write it.
    void process_key(int key) {
        if (!ready()) return;
        if (key == ENAGA_KEY_OK) {
            if (!gain_) return;
            chop::scale(sample_.data(), int(sample_.channels()), edit_.start(), edit_.end(), gain());
            Line done;
            add_gain(done);
            notice_.show(done);
            gain_ = 0;
            changed();
        }
        if (key == ENAGA_KEY_F2) {
            float p = trim_peak();
            if (p <= 0.0f) { notice_.show("SILENT"); return; }
            chop::scale(sample_.data(), int(sample_.channels()), edit_.start(), edit_.end(), 0.989f / p);   // -0.1 dB
            notice_.show("NORMALISED");
            changed();
        }
        if (key == ENAGA_KEY_F3) { if (voice_on_) silence(); else play(edit_.start(), edit_.end()); }
    }
    float gain() const { return enaga::dsp::db_to_gain(0.5f * float(gain_)); }
    void changed() {
        wave_.refresh();
        peak_known_ = false;
    }
    // The trim's peak, found again after an edit.
    float trim_peak() {
        if (!peak_known_) peak_ = chop::peak(frames(), edit_.start(), edit_.end());
        peak_known_ = true;
        return peak_;
    }
    chop::SaveFormat save_format() const {
        chop::SaveFormat f;
        f.encoding = bits_ == 3 ? enaga::wav::floating : enaga::wav::pcm;
        f.bits = uint16_t(bits_ == 0 ? 8 : bits_ == 1 ? 16 : bits_ == 2 ? 24 : 32);
        f.channels = chop::Channels(channels_);
        f.rate = kRates[rate_];
        return f;
    }

    void draw_process(enaga::Canvas &canvas) {
        draw_wave(canvas, false);
        if (!ready()) return;
        Line a("A GAIN ");
        add_gain(a);
        canvas.text(0, 78, a, 10);
        float p = trim_peak();
        Line peak("PEAK ");
        add_db(peak, p);
        if (gain_) { peak.add(" THEN "); add_db(peak, p * gain()); }
        canvas.text(0, 88, peak, p * gain() > 1.0f ? 15 : 8);
        canvas.text(0, 98, Line("B ").number(int(kRates[rate_])).add(" HZ  C ").add(kBits[bits_]), 10);
        canvas.text(0, 108, Line("D ").add(kChannels[channels_]), 10);
        ui::text_right(canvas, 108, "F3:PLAY", 6);
        ui::hint_line(canvas, "OK:GAIN F2:NORMALISE");
    }
    // The gain: "+1.5 DB", "-6.0 DB".
    void add_gain(Line &line) const {
        int g = gain_ < 0 ? -gain_ : gain_;
        line.add(gain_ > 0 ? "+" : gain_ < 0 ? "-" : "").number(g / 2).add(g & 1 ? ".5" : ".0").add(" DB");
    }
    // A level in dB, a tenth at a time: "-3.1", "+0.4", "-INF".
    static void add_db(Line &line, float level) {
        if (level <= 0.00001f) { line.add("-INF"); return; }
        int tenths = int(enaga::dsp::gain_to_db(level) * 10.0f + (level >= 1.0f ? 0.5f : -0.5f));
        int t = tenths < 0 ? -tenths : tenths;
        line.add(tenths < 0 ? "-" : "+").number(t / 10).add('.').number(t % 10);
    }

    // ---- SLICE ----

    void slice_key(int key) {
        if (!ready()) return;
        switch (key) {
        case ENAGA_KEY_OK: {
            if (voice_on_) { silence(); return; }
            uint32_t first, last;
            edit_.slice(edit_.slice_at(cursor_), first, last);
            play(first, last);
            return;
        }
        case ENAGA_KEY_F2:
            if (!edit_.add(cursor_)) notice_.show(edit_.markers() == chop::max_markers ? "99 SLICES AT MOST" : "NOT HERE");
            return;
        case ENAGA_KEY_F3: edit_.remove(edit_.nearest(cursor_)); return;
        case ENAGA_KEY_F4: edit_.even(even_); return;
        case ENAGA_KEY_F5: notice_.show(Line().number(edit_.detect(frames(), sensitivity_) + 1).add(" SLICES")); return;
        case ENAGA_KEY_F6: edit_.clear(); return;
        case ENAGA_KEY_F7: {
            char name[ui::TextEntry::max_chars + 1];
            stem(path_[0] ? base_of(path_) : "SAMPLE", name, sizeof name);
            asking_ = kChopAs;
            entry_.open("CHOP INTO /SAMPLES/", name);
            return;
        }
        default: return;
        }
    }

    void draw_slice(enaga::Canvas &canvas) {
        draw_wave(canvas, true);
        if (!ready()) return;
        Line a("A ");
        add_time(a, cursor_);
        a.add("  ").number(edit_.slice_at(cursor_) + 1).add('/').number(edit_.slices());
        if (last_bank() > 0) a.add(" P").number(bank() + 1);
        canvas.text(0, 78, a, 10);
        canvas.text(0, 88, Line("C EVEN ").number(even_).add("  D FIND ").number(sensitivity_), 10);
        ui::hint_line(canvas, "F2:ADD F3:DEL F4:EVEN", 2);
        ui::hint_line(canvas, "F5:FIND F6:CLR", 1);
        ui::hint_line(canvas, "F7:CHOP B:ZOOM V:MOVE");
    }

    // ---- FILES ----

    void files_key(int key, bool down) {
        if (down && key == ENAGA_KEY_F2 && under_cursor(target_)) {
            char name[ui::TextEntry::max_chars + 1];
            stem(base_of(target_), name, sizeof name);
            asking_ = kRename;
            entry_.open("RENAME", name);
            return;
        }
        if (down && key == ENAGA_KEY_F3) return move_key();
        if (down && key == ENAGA_KEY_F4 && under_cursor(target_)) {
            asking_ = kDelete;
            dialog_.open(Line("DELETE\n").add(base_of(target_)).add('?'), "DELETE", "KEEP");
            return;
        }
        if (browser_.key(key, down) == Action::chosen) {
            open(browser_.path());
            page_ = kTrim;
        }
    }

    // F3 picks up what is under the cursor; F3 again puts it in the folder shown (or, in its own, leaves it).
    void move_key() {
        if (!moving_[0]) {
            if (under_cursor(moving_)) notice_.show("F3 IN ITS NEW FOLDER");
            return;
        }
        char folder[kPathBytes], to[kPathBytes];
        folder_of(moving_, folder);
        if (same(folder, browser_.folder())) { moving_[0] = 0; notice_.show("NOT MOVED"); return; }
        join(to, browser_.folder(), base_of(moving_));
        int32_t r = enaga::files::rename(moving_, to);
        notice_.show(r == ENAGA_FILE_OK ? "MOVED" : enaga::files::error_name(r));
        if (r == ENAGA_FILE_OK) { renamed(moving_, to); relist(); }
        moving_[0] = 0;
    }

    bool under_cursor(char *out) const {
        if (browser_.loading() || browser_.count() == 0) return false;
        join(out, browser_.folder(), browser_.name(browser_.cursor()));
        return true;
    }
    void relist() {
        char folder[kPathBytes];
        ui::detail::copy(folder, kPathBytes, browser_.folder());
        browser_.open(folder, ".WAV");
    }
    // The open sample's path follows its file, or a folder it is in.
    void renamed(const char *from, const char *to) {
        if (!within(path_, from)) return;
        char rest[kPathBytes];
        ui::detail::copy(rest, kPathBytes, path_ + ui::detail::length(from));
        ui::detail::copy(path_, kPathBytes, to);
        append(path_, rest);
    }

    void draw_files(enaga::Canvas &canvas) {
        browser_.draw(canvas, ui::body_top, ui::body_bottom - 10);
        if (moving_[0]) {
            ui::hint_line(canvas, Line("MOVING ").add(base_of(moving_)), 1);
            ui::hint_line(canvas, "F3: PUT IT HERE");
        } else {
            ui::hint_line(canvas, "OK:OPEN F2:NAME", 1);
            ui::hint_line(canvas, "F3:MOVE F4:DELETE");
        }
    }

    // ---- names and questions ----

    void named() {
        const char *text = entry_.text();
        Asking asked = asking_;
        asking_ = kNothing;
        if (!text[0]) return;
        enaga::files::Info info;
        if (asked == kSaveAs) {
            char folder[kPathBytes];
            if (path_[0]) folder_of(path_, folder); else ui::detail::copy(folder, kPathBytes, "/SAMPLES");
            if (!writable(folder)) ui::detail::copy(folder, kPathBytes, "/SAMPLES");
            join(target_, folder, text);
            append(target_, ".WAV");
            if (enaga::files::info(target_, info) == ENAGA_FILE_OK) {
                asking_ = kReplaceSave;
                dialog_.open(Line("REPLACE\n").add(base_of(target_)).add('?'));
                return;
            }
            save();
        }
        if (asked == kChopAs) {
            join(target_, "/SAMPLES", text);
            if (enaga::files::info(target_, info) == ENAGA_FILE_OK) {
                asking_ = kReplaceChop;
                dialog_.open(Line("/SAMPLES/").add(text).add("\nIS THERE: REPLACE\nITS SLICES?"));
                return;
            }
            chop_slices();
        }
        if (asked == kRename) {
            char folder[kPathBytes], to[kPathBytes];
            folder_of(target_, folder);
            join(to, folder, text);
            const char *base = base_of(target_);
            int dot = -1;
            for (int i = 0; base[i]; i++) if (base[i] == '.') dot = i;
            if (dot > 0) append(to, base + dot);         // the extension stays
            int32_t r = enaga::files::rename(target_, to);
            notice_.show(r == ENAGA_FILE_OK ? "RENAMED" : enaga::files::error_name(r));
            if (r == ENAGA_FILE_OK) { renamed(target_, to); relist(); }
        }
    }

    void answered() {
        if (asking_ == kReplaceSave) save();
        if (asking_ == kReplaceChop) chop_slices();
        if (asking_ == kDelete) {
            int32_t r = enaga::files::remove(target_);
            notice_.show(r == ENAGA_FILE_OK ? "DELETED" : enaga::files::error_name(r));
            if (r == ENAGA_FILE_OK) {
                if (same(path_, target_)) path_[0] = 0;  // still in memory, with no file
                relist();
            }
        }
    }

    bool writable(const char *folder) const {
        return within(folder, "/SAMPLES") || within(folder, "/RECORD") || within(folder, enaga::files::data_folder());
    }

    // The trim to a temporary file beside the target; saved() puts it in the target's place and opens it.
    void save() {
        char folder[kPathBytes];
        folder_of(target_, folder);
        join(temporary_, folder, "CHOP.TMP");
        enaga::files::remove(temporary_);
        saving_ = kSaveAs;
        saver_.add(temporary_, frames(), edit_.start(), edit_.end(), save_format());
        saver_.start();
    }

    void chop_slices() {
        int32_t r = enaga::files::make_folder(target_);
        if (r < 0) { notice_.show(enaga::files::error_name(r)); return; }
        const char *name = base_of(target_);
        for (int i = 0; i < edit_.slices(); i++) {
            uint32_t first, last;
            edit_.slice(i, first, last);
            char path[kPathBytes];
            join(path, target_, name);
            Line n("-");
            n.number(i + 1, 2, '0').add(".WAV");
            append(path, n);
            saver_.add(path, frames(), first, last, save_format());
        }
        saving_ = kChopAs;
        chopped_ = edit_.slices();
        saver_.start();
    }

    void saved() {
        int32_t r = saver_.result();
        if (r != ENAGA_FILE_OK) { notice_.show(enaga::files::error_name(r)); return; }
        if (saving_ == kChopAs) {
            notice_.show(Line().number(chopped_).add(" FILES SAVED"));
            relist();
            return;
        }
        enaga::files::remove(target_);
        r = enaga::files::rename(temporary_, target_);
        notice_.show(r == ENAGA_FILE_OK ? "SAVED" : enaga::files::error_name(r));
        if (r == ENAGA_FILE_OK) { open(target_); relist(); }
    }

    // ---- state ----

    // The sample, its trim and slices, and how they are shown.
    enaga::dsp::Sample sample_;
    enaga::wav::Loader loader_;
    chop::Edit edit_;
    chop::Saver saver_;
    ui::Waveform wave_;
    char path_[kPathBytes] = {}, open_next_[kPathBytes] = {};
    uint32_t cursor_ = 0, focus_ = 0;
    int even_ = 8, sensitivity_ = 5, chopped_ = 0;
    int bank_ = 0;                                // the pads' bank as chosen; bank() as there are slices now
    int last_bank() const { return (edit_.slices() - 1) / kPads; }
    int bank() const { return bank_ < last_bank() ? bank_ : last_bank(); }
    int gain_ = 0, rate_ = 0, bits_ = 2, channels_ = chop::stereo;   // PROCESS's knobs (gain in half dB)
    float peak_ = 0.0f;
    bool peak_known_ = false;
    int page_ = kRec;

    // The card.
    ui::FileBrowser browser_;
    ui::TextEntry entry_;
    ui::Dialog dialog_;
    ui::Notice notice_;
    Asking asking_ = kNothing, saving_ = kNothing;
    char target_[kPathBytes] = {}, temporary_[kPathBytes] = {}, moving_[kPathBytes] = {};

    // Recording.
    enaga::wav::Writer take_;
    uint8_t *ring_ = nullptr;
    char take_path_[kPathBytes] = {};
    uint32_t take_number_ = 1;
    int rec_format_ = 1, rec_channels_ = chop::stereo;
    int threshold_ = kTriggerOff;
    float trigger_ = 0.0f;
    float preroll_[2 * kPreroll] = {};                 // audio's own
    uint32_t preroll_at_ = 0;

    // Written by the main context, read by audio.
    volatile State state_ = kIdle;
    volatile uint32_t monitor_ = 0, preroll_frames_ = 0, recording_channels_ = chop::stereo;
    volatile uint32_t play_first_ = 0, play_last_ = 0, asked_ = 0;
    // Written by audio, read by the main context.
    volatile uint32_t heard_ = 0, playhead_ = 0;
    volatile bool voice_on_ = false;
    volatile float block_peak_[2] = {0.0f, 0.0f};
    volatile bool previewing_ = false;
    enaga::dsp::SamplePlayer voice_;                   // audio's own
    chop::Preview preview_;                            // set by the main context, run by audio (preview.hpp)
    // Main context only.
    float level_[2] = {}, hold_[2] = {};
    uint32_t hold_since_[2] = {};
};

ENAGA_APP(Chop)
