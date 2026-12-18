# Chop

An [Enaga](https://github.com/seawaffle/enaga) app for recording and editing samples. Chop records takes, trims them,
slices them and chops the slices into files. It also renames, moves and deletes the samples on the card.

## Pages

The selection buttons move between the five pages. Each page lists its keys along the bottom of the screen.

| Page | Knobs | Keys |
|---|---|---|
| **REC** | A trigger level (off, or -48 to 0 dB), B monitor level, C format (16-bit, 24-bit, float), D channels (stereo, mono, left, right) | OK arms a take, or starts it when the trigger is off; OK again stops it |
| **TRIM** | A start, B end, C zoom | OK plays the trimmed part; F2 saves it |
| **PROCESS** | A gain (-24 to +24 dB), B sample rate (48 kHz down to 8 kHz), C bits (8, 16, 24, float), D channels (stereo, mono, left, right) | OK applies the gain to the trimmed part; F2 normalises it; F3 plays it |
| **SLICE** | A cursor, B zoom, C how many even slices, D how readily transients count (1 to 10); VALUE moves the marker nearest the cursor | OK plays the slice at the cursor; F2 adds a marker there; F3 removes the nearest one; F4 slices evenly; F5 slices at the transients; F6 clears the markers; F7 chops |
| **FILES** | VALUE moves the cursor | OK opens a WAV or goes into a folder; LEFT goes up, RIGHT goes in; F2 renames; F3 moves (press F3 again in the new folder); F4 deletes |

The pads play the slices, pad 1 the first. With more than 15 slices, the octave keys move the pads to the next 15
and back: on SLICE, `P2` means pad 1 plays slice 16. The slices the pads play have bright numbers. On SLICE, pressing
a pad also moves the cursor to that slice.

## Recording

Takes go to `/RECORD/TAKE001.WAV`, `TAKE002.WAV` and so on, using the first free number. With a trigger level set,
an armed take waits for the input to reach that level. It also keeps the 43 ms before that point, so the first hit
isn't cut. When a take stops, it opens on TRIM.

## Saving and chopping

- **Save** (F2 on TRIM) asks for a name and writes the trimmed part to the sample's folder. If that folder can't be
  written to, it saves in `/SAMPLES`. Then it opens the saved file. If the name is taken, Chop asks before replacing
  the file. The new file is written in full before the old one is removed.
- **Chop** (F7 on SLICE) asks for a name and writes each slice to `/SAMPLES/<NAME>/<NAME>-01.WAV`, `-02` and so
  on. If the folder exists, Chop asks before replacing the slices in it.

Both write in the format set on PROCESS: the sample rate, the bits, and the channels. Mono averages the two
channels; left or right keeps one of them. Chop works at 48 kHz and converts on the way in and out: a file at
another rate is converted when it opens, and a lower rate on PROCESS is converted to when saving.

On PROCESS, the peak line shows the trimmed part's current peak and, with a gain set, the peak after applying
it. That figure turns bright if the result would clip. Normalise brings the peak to -0.1 dB.

Whatever plays while PROCESS is showing (F3, or a pad) is heard as it would be saved: with the gain not yet
applied, the channels chosen, the bits rounded, and at a lower rate converted down and back up. The knobs change
it as it plays. At a lower rate this adds a few milliseconds of delay: 2.7 ms at 44.1 kHz, 6 ms at 8 kHz. Other
pages play the sample as it is in memory.

Apps may write only in `/SAMPLES`, `/RECORD` and their own data folder. Renaming, moving or deleting anything
elsewhere shows DENIED.

## Limits

- The sample is kept in memory as 32-bit float, so a long file may show NO MEMORY.
- There are 99 slices at most, played 15 at a time from the pads.
- Names are up to 16 characters: A to Z, 0 to 9, space and `- + . # !`.
- Browsing the whole card (LEFT up past `/SAMPLES`, RIGHT into folders) needs an Enaga SDK newer than 1.0.0. Built
  with 1.0.0, the browser stays inside `/SAMPLES`.

## Building

```
enaga build .     # build/APP.ENA
enaga test .      # the editing and saving tests, on this PC
enaga send .      # run it on a unit over USB
```
