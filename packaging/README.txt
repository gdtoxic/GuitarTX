GuitarTX {{VERSION}} (Windows x64)
==============================

Standalone guitar processor in the Doom / Mick Gordon spirit:
Noise Gate, Compressor, Wah, Overdrive, Distortion (amp models Modern / American / British / Doom Fuzz / Tight,
power amp: Power / Sag / Resonance), Cabinet (IR or built-in models, two IRs with a mix, mic position / distance),
Harmonizer (in key), Modulation (chorus / flanger / phaser / tremolo), EQ, Tone Match, Sub 808, Chaos,
Pitch, Glitch (stutter / glitch / freeze), Delay, Reverb, drum machine, looper,
Master compressor + limiter, Tuner, visual route with split / merge anywhere, 4 scenes, effect library, presets.

Run: GuitarTX.exe (no installer needed).
VST3 plugin: copy the folder VST3\GuitarTX.vst3 to C:\Program Files\Common Files\VST3 and rescan plugins in your DAW.
     DAW tempo drives drums / looper / Glitch Sync; drums start and stop with the DAW transport (settings button).
     Automation: Control 1-8 = MIDI CC 102-109 on channel 16 - assign with MIDI Learn. State is saved in the project.
Audio: settings button (sliders icon) -> Audio / MIDI device: pick your interface (ASIO recommended).
     Same menu: Interface scale 80-125 %. CPU load is shown at the bottom right.
Tuner: TUNER button (Esc to close). Mutes the output while open (can be turned off).
MIDI: MIDI button. Right-click a knob -> MIDI Learn (expression pedal), right-click a pedal title -> footswitch.
     Switch mode Toggle (each press) or Hold (on while pressed, off when released): pedals, scenes,
     tuner, record, drums, LISTEN. Double-click a row in the MIDI window to switch.
     Tap tempo for Glitch. Program Change N -> preset N+1. Enable MIDI inputs in Settings.
Recorder: REC button - DI (dry) + Wet (processed) WAV files in Documents\GuitarTX\Recordings.
     While the looper plays, recording starts exactly at the next loop cycle (REC menu -> Start with the loop).
     Re-amp (menu next to REC): plays a DI file through the current preset and records it again.
Sampler: INPUT section next to the input knob - load a WAV / AIFF / FLAC / MP3, the guitar plays it:
     each pick starts the sample at the note you play (single notes). Menu: root note, transpose,
     follow pitch, dynamics, sensitivity, level. Round button: on / off.
Audio buffer: Settings -> Audio. Many ASIO drivers offer only the buffer set in their own panel -
     press Driver panel, choose 128 or 64 samples there.
Drums: DRUMS button (play / stop next to it). Kits Doom / Metal / Industrial or your own WAV per track,
     32-step sequencer, 14 factory patterns, global tempo + Tap. Your patterns: %APPDATA%\GuitarTX\Patterns
     Tabs: Pattern / Generate / From riff. "Play a riff": play a riff, stop - tempo and a matching beat are set.
     "Follow me": drums start with your first note and follow your tempo. Generate by style, Vary, fills every 2 / 4 / 8 loops.
     LISTEN takes are saved to Documents\GuitarTX\Recordings\Listen (last 30).
Looper: LOOP button. The big button says what it does: Record -> Play -> Overdub (Space), Stop, Undo / Redo, x2,
     Load WAV (your file as a loop), Clear, Save WAV
     (Documents\GuitarTX\Recordings\Loops). With drums the loop snaps to bars; without drums the first loop
     sets the tempo and starts the drums. Footswitch: press - main, double press - stop, hold 2 s - clear.
Route: drag pedals, "+" on a wire opens the library and adds the pedal there, click a pedal for its knobs, right-click for menus.
     Split / Merge (diamonds, draggable): paths A and B. Split: Y (both) or Crossover (lows to B, highs to A).
     Merge: Path A / B ON-OFF, level and pan per path. Path B: Serial or Blend (old parallel lane).
Library: LIBRARY button - effect cards with "where to put it", search, drag onto a wire, route templates.
Scenes: tabs Scene 1-4 - knob values / On-Off / path levels / Master per scene. Right-click a tab to copy or rename.
     MIDI: Scene 1-4, Next scene. Old snapshots A/B open as scenes 1 and 2.
Preset browser: Browse button - search, favourites, tags, folders, import / export (.gtxpreset).
Presets: %APPDATA%\GuitarTX\Presets

Source code: https://github.com/gdtoxic/GuitarTX
License: GNU AGPLv3 (see LICENSE.md). Third-party notices: THIRD_PARTY_NOTICES.md
