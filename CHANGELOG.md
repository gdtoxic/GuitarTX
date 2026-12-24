# Changelog

All notable changes to GuitarTX. Format: [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), versions: [SemVer](https://semver.org/).

## [0.7.1] - 2026-12-24

Cleaner route editing, interface polish and 30 new factory presets built on routes and scenes.

### Added
- **30 factory presets (150 in total)** in two new categories. Every one uses named scenes; loudness of every
  preset and every scene is matched (-16 LUFS-like target, leads a little louder).
  - **Live Scenes** - whole songs in 4 tabs: Metal Song: 4 Parts, Wet / Dry Studio, Stereo Dual Amp,
    Tight Lows Crossover, Ambient Clean Swells, Blues Night, Djent Chug & Clean, Doom Live Set, Nu-Metal Song,
    Pop-Punk Power, Strummer, 80s Arena, Funk Machine, NY Compression, Studio Double.
  - **Split Lab** - experiments with paths, crossover and stereo: Intensity Dial (each scene adds more chaos and
    sub), Left Brain Right Brain, Glitch Cathedral, Shimmer Wall, Bass Synth Split, Space Station Echo,
    Twin Harmony, Rotary Ghost, Whale Song, Radio Crossover, 808 Earthquake, Drone Machine, Arp Machine,
    Dual Wah Duel, Frequency Duel.

### Changed
- **An empty scene sounds like Scene 1** (before: like the scene you came from). Clicking through the tabs of a
  preset no longer marks it as modified.
- **"+" on the route opens the effect library** instead of a separate menu. The chosen "+" lights up on the route,
  and a click on a card puts the pedal exactly there. The old sort option (by group / A-Z) is gone.
- **Split the signal here** is a separate, bold button in the library, shown when the chosen "+" can take a split.
- **Library is docked on the right**: the route and the knobs move aside instead of hiding under it. Route templates
  are one menu at the bottom, tips appear only when there is something to say, more room for the cards.
- **Merge**: "A mute / B mute" replaced by **Path A / Path B: ON / OFF**, placed before each path's level and pan.
  Presets saved in 0.7.0 open with the same paths on and off.
- **On / Off parameters** in all panels are ON / OFF buttons instead of a checkbox labelled "On".
- Removed the hint line next to the scene tabs; tooltips explain the same.
- MIDI window: Prev / Next preset in order, scene actions in one row (Scene 1-4, Next scene, Toggle 1 / 2),
  an explanation when there are no mappings yet, clearer help text.
- Preset browser: presets with scenes are marked SCENES (search "scenes"; "A/B" still works).
- Pedal status text shrinks to fit the pedal (e.g. "4X12 MODERN"), the Master button is written "Master".

## [0.7.0] - 2026-12-23

Visual signal route with split / merge anywhere, 4 scenes per preset, pedals as pictures, effect library for beginners.

### Added
- **Route with Split / Merge**: the chain is now Serial → **Split** → path **A** | path **B** → **Merge** → Serial.
  The split and merge points can sit anywhere in the chain, and each path holds any number of pedals.
  - **Split** modes: **Y (both)** — both paths get the same signal; **Crossover** — lows to path B, highs to path A
    (frequency 60–3000 Hz, Linkwitz-Riley, flat sum).
  - **Merge**: level, pan and mute for each path.
  - Path B can be **Serial** (its own chain) or **Blend** (each pedal taps the split and is mixed in — the old
    parallel lane).
- **4 scenes per preset** (tabs above the route, like snapshots in hardware processors): each scene keeps pedal
  On/Off, all knobs, path levels / pans and Master. Pedals and their order are shared. Switching is instant, without
  rebuilding the chain. Right-click a tab: copy to another scene, rename. A dot on a knob label shows a value that
  differs from Scene 1. MIDI: **Scene 1–4** and **Next scene** (MIDI window → SCENES).
- **Pedals as pictures**: category colours, mini-knobs, LED, name plate, status line, footswitch (click = On/Off),
  cabinet with a grille; split and merge are diamonds.
- **Visual route editor** (replaces the old list): drag pedals between Serial / A / B rows, drag the split and merge
  diamonds, **+** on any wire adds a pedal there (including "Split the signal here"), click a pedal for its
  parameters, right-click menus (duplicate, remove, MIDI footswitch, path B mode, remove split), horizontal scroll
  for long chains.
- **Effect library** (Library button): a card per effect with a short description and where to put it, search,
  click to add after the selected pedal or drag onto a wire; soft tips about the current chain (e.g. reverb before
  the drive); route templates **Basic rig**, **Wet / Dry**, **Low / High split**, **Dual amp (stereo)**.

### Changed
- Presets format v3. Old presets and DAW projects load as before: the old parallel lane becomes a split at the start
  of the chain with path B in Blend mode; snapshots A/B become scenes 1 and 2. All 120 factory presets sound the same
  (checked by a test, max difference 1.2e-7).
- Undo / Redo, Compare, MIDI and the VST3 plugin work with routes and scenes. The MIDI "Snapshot A/B" action now
  toggles Scene 1 / 2.
- Header A/B buttons are replaced by the scene tabs.

### Tests
- Split / Merge: Y sum, crossover flatness, path level and pan; route engine (placement, moving the split / merge,
  Path B modes); scenes (switching, copying, legacy snapshots); migration of all factory presets; loudness of all
  presets.

## [0.6.0] - 2026-12-20

VST3 plugin, own WAV in the looper, recording from the loop start, new Drums and Looper windows.

### Added
- **VST3 plugin** (`VST3\GuitarTX.vst3` in the zip, copy it to `C:\Program Files\Common Files\VST3`): the same
  chain, presets, snapshots, drums and looper inside a DAW (Reaper, Cubase, Studio One, Ableton Live, FL Studio).
  The standalone exe stays.
  - The DAW tempo drives the drums, the looper and Glitch with Sync.
  - **Drums start and stop with the DAW transport**, from the next bar of the timeline: press Play on the drums once,
    then they follow Play / Stop of the DAW (settings button → VST3 plugin; on by default).
  - **Automation**: parameters Control 1–8 act as MIDI CC 102–109 on channel 16 — assign them to any knob or switch
    with MIDI Learn (right-click the knob, then move Control N in the DAW). MIDI from the track works as from a pedal.
  - The whole state (chain, preset, A/B, gains, drums, MIDI mappings, looper settings) is saved in the DAW project;
    several instances are independent.
  - Recorder, tuner, sampler work as in the app; audio device settings are hidden (the DAW owns the device).
- **Own WAV in the looper**: Looper window → Load WAV (WAV / AIFF / FLAC, up to 60 s, any sample rate). The file
  replaces the loop and plays right away — with the drums playing, from the next bar; without them the loop sets the
  tempo like a recorded one.
- **Recording from the loop start**: while the looper plays, REC starts exactly at the beginning of the next loop
  cycle (sample-accurate, all tracks and stems) — loop takes line up in a DAW. REC ▾ → Start with the loop
  (on by default); the record button shows "Wait loop" until then.

### Changed
- **Drums window redesigned**: the top row is always **Play** — play, tempo, Tap, kit, level, fill and
  **Follow me** (ex-FOLLOW, now a checkbox). Below are three tabs — where the beat comes from:
  **Pattern** (library, save / delete / clear, grid / steps / swing), **Generate** (style, density, Generate,
  Vary, From riff) and **From riff** (big **Play a riff** button — ex-LISTEN — with a hint of what is happening,
  from a file, from the last DI recording, **Another beat for the riff** — ex-RIFF). The step grid is always visible.
- **Looper window redesigned**: one big button that says what it will do — **Record**, **Play**, **Overdub**;
  under it Stop / Undo / Redo / x2; a Files row (Load WAV, Save WAV, Clear) and a Settings row (drums with the loop,
  level). A hint line explains the current state.
- MIDI Learn menus belong to their own window (several plugin instances do not mix up).

### Tests
- Loop from a 44.1 kHz WAV: length, position of a click after resampling, repeat period, tempo from the length.
- Recording armed at an exact sample: DI, Wet and stems start on that sample, equal lengths.
- Plugin engine: no audio device, host tempo applied, finite output.

## [0.5.3] - 2026-12-17

Recording stems, even preset loudness, Auto level for the input.

### Added
- **Recorder stems**: Record stems (REC ▾ menu) writes three more stereo WAV tracks next to DI / Wet —
  **Guitar** (processed guitar without loop and drums), **Loop** (the looper only) and **Drums** (the drum
  machine only). All tracks start together and have the same length, ready for a DAW. Stems are taken before
  the Output knob: Guitar + Loop + Drums = Wet before Output. Works in re-amp too.
- **Master Level** — the preset volume, after the master compressor and before the limiter. It is part of the preset
  and of snapshots A / B (a solo boost on B, for example).
- **Auto level** for the input: right-click the IN knob → Auto level, play hard for 5 seconds — Input gain is set so
  your guitar peaks at -12 dBFS, the level the factory presets are matched for. Warns if the interface clips or the
  signal is too weak; Cancel and Reset to 0 dB in the same menu.
- **Preset name in recording file names**: `GuitarTX 2026-12-18 21-05-33 Doom Rhythm Wet.wav` (re-amp and stems too).

### Changed
- **All 120 factory presets level-matched**: each preset's Master Level is set from a loudness measurement
  (K-weighted, BS.1770) of a live riff and chords at a typical DI level. The spread went from 11 dB
  (-21.2 .. -10.2) to under 1 dB (-16.5 .. -15.8). Loud high-gain presets no longer hit the limiter all the time;
  clean and ambient presets are no longer quiet.
- **Snapshot B level-matched too**: factory presets can set Master Level per snapshot. B is as loud as A, and where B
  is the solo of a rhythm sound (Doom Rhythm, Tight Chug, Rectifier Wall, Classic Rock Stack and 10 more) it is
  1.5 dB louder. Before, B ranged from -18 to -10 dB (Clean to Crush B was 6 dB louder than A).
- A preset from an older session is not marked modified because of the new Master Level.
- CI: GitHub Actions on Node.js 24 (actions/checkout v5, actions/upload-artifact v6); the test log is verbose.

### Tests
- Stems: guitar / loop / drums separated sample-exact (error < 1e-5), equal lengths, 5 files.
- Preset loudness: every factory preset rendered offline (main chain, parallel branches, Master) and kept within
  -16 ± 1 dB, snapshot B within -17 .. -13.5 dB; machine-readable reports (LOUD / LOUDB) in the log.
- File names: the preset name is cleaned of characters not allowed in file names.

## [0.5.2] - 2026-12-06

Undo / Redo, Compare, 30 new presets, sorting of presets and pedals.

### Added
- **Undo / Redo** of edits: buttons next to the preset, **Ctrl+Z**, **Ctrl+Y** / **Ctrl+Shift+Z**.
  - One turn of a knob is one step (an edit is taken when the value has held for ~0.2-0.4 s); up to 100 steps.
  - Pedal chain edits are undone too: a pedal added, removed or moved, Copy A to B.
  - Knob-only steps change just the values that differ: no chain rebuild, no gap in the sound, the knobs glide
    (v0.5.1 smoothing); a chain step rebuilds it like a preset load and keeps the selected pedal position.
  - Undo keeps the active snapshot (A or B); switching A / B is not an edit.
  - The status line names what changed ("Undo: Distortion", "Redo: Pedal chain").
  - Knobs mapped to MIDI CC (expression pedal) are not recorded, and Undo leaves them where the foot is.
  - Loading a preset starts a new history.
- **Compare**: the ⇄ button (active when the preset is modified) plays the saved preset, a second click returns
  your edits. Turning a knob while comparing continues from the saved preset; Undo still brings your version back.
  The session remembers the saved preset, so Compare works after a restart.

- **30 new factory presets** (120 in total) in two new categories:
  - **Classics** (16) — well-known sounds: Surf Spring Clean, Rockabilly Slapback, Texas Blues Crunch, Funk Chicken
    Scratch, Jangle 12-String, Classic Rock Stack, 80s Arena Solo, Desert Stoner Fuzz, Neo-Classical Shred, Dream Pop
    Shimmer, Post-Rock Build, Reggae Skank, Country Chicken Pickin', Synthwave Lead, Spaghetti Western, Prog Clean Interlude;
  - **Experimental** (14) — the guitar as a synth: Octave Cascade, Underwater, Alien Transmission, Glass Harmonica,
    Theremin Ghost, Gated Chop, Sub Quake, Endless Organ, Rubber Band, Wormhole, Ghost Choir, Mosquito Swarm, Music Box,
    Sci-Fi Laser.
- **Preset sorting**: Library order / Name / Genre — in the browser (next to the search box) and in the quick list
  (Sort submenu). Name sorting is natural ("Preset 9" before "Preset 10"); Genre sorts by style, then by name
  (user presets by folder). The choice is remembered. Program Change numbers and ‹ › keep the library order.
- **Pedal menu (+) grouped**: Dynamics, Filter & EQ, Drive, Cabinet & Tone, Pitch, Modulation, Time, Special — in
  signal-chain order, alphabetical inside a group; or one A-Z list (Sort submenu at the bottom, remembered).

### Changed
- The preset name field is narrower (264 px) to fit Undo / Redo / Compare in the header.
- With Name / Genre sorting the browser lists strictly by that key (favourites are no longer moved to the top).

### Tests
- Edit history: settling, one step per knob turn, Undo / Redo in place, chain Undo with rebuild, A / B, step limit,
  expression-mapped parameters, Compare (on / off / edit while comparing), old sessions without a saved preset.
- Factory preset validation: every pedal type, parameter id and value range of all 120 presets, unique names.
- Sorting: by name (natural, case-insensitive), by genre, library order; the sort mode persists; every pedal has a group.
- "ALL TESTS PASSED" is printed after the last stage.

## [0.5.1] - 2026-11-05

### Added
- **Sampler** on the input (new **INPUT** section in the top strip): load a WAV / AIFF / FLAC / MP3 and the guitar
  plays it — every pick starts the sample from the beginning (one-shot), transposed to the note you play
  (single notes). The sample's root note is found on loading (or set by hand); Transpose, Follow pitch off
  (the sample at its own pitch — hits, stabs, phrases), Dynamics (louder when you pick harder), pick
  sensitivity, level. While it is on, the rest of the rig hears only the sample. The round button switches it
  on / off (or loads a sample), the text opens the menu; MIDI action **Sampler**. Latency: a few ms for high
  notes, ~25 ms for E2, ~35 ms for A1 (the pitch needs two periods of the string).
- REC, LOOP and DRUMS sections are narrower to make room; the loop shows its length (bars are the segments).
- **Audio settings**: buffer size and round-trip latency line, a hint for the current driver type and a
  **Driver panel** button (ASIO drivers that offer only one buffer size have it set in their own panel).

### Fixed
- **Crackle at small audio buffers** with Harmonizer / Pitch: the harmonizer's pitch tracking is now ~4× lighter
  (short YIN window at 8 kHz) and the pitch shifter's splice search ~2× lighter — the worst audio block of the
  harmonizer dropped from ~470 to ~230 µs (buffer 64 = 1333 µs).
- **Harmonizer**: steadier voices — a new note is taken after two matching measurements (octave jumps after three),
  so the harmony no longer flickers on pick attack and slides; low notes down to 40 Hz (drop / 8-string tunings).
- **Compressor**: no more distortion of low notes at short release (peak detector with a 12 ms hold:
  THD at 82 Hz 9 % → 0.7 %); Threshold and Ratio move smoothly.
- **Clicks when turning knobs / MIDI / snapshots** removed: tone filters glide to new settings (Distortion
  Bass / Mid / Treble / Presence / Resonance, EQ, Pitch Tone, Sub 808 Tone, Cabinet mic, Delay, Reverb, Glitch),
  Wah Q, Sub 808 Level and Modulation Feedback are smoothed.
- **Modulation**: switching Chorus / Flanger / Phaser / Tremolo crossfades (~10 ms) instead of clicking.
- **Cabinet**: turning **Mic Dist** no longer clicks (the reflection delay glides).
- **Drums window**: the **RIFF** button and the Swing slider were cut off ("...") at the default window width;
  the minimum window width is now 1000 px.

### Tests
- A stress stage for every effect: random knob jumps, smooth sweeps and 15 % ↔ 85 % jumps for each parameter,
  extreme values (no NaN / Inf), worst audio block at buffer 64; compressor THD check.

## [0.5.0] - 2026-10-31

### Added
- **Compressor** pedal: threshold, ratio, attack, release, makeup, **Mix** (parallel compression), soft knee,
  gain reduction on the pedal.
- **Modulation** pedal: **Chorus**, **Flanger** (feedback +/-), **Phaser** (6 stages, feedback), **Tremolo**;
  rate, depth, mix, stereo width (the right channel is a quarter period off).
- **Wah** pedal (350 Hz – 2.2 kHz, Q): **Pedal** — Position for an expression pedal (right-click → MIDI Learn),
  **Auto** — opens with your picking (Sens), **LFO**.
- **Harmonizer**: two voices **in key** (Key + Scale: major, minor, harmonic minor, dorian, phrygian, mixolydian),
  ±3rd / 4th / 5th / 6th / octave; the pitch is tracked, so a third is major or minor as the key wants. Play single notes.
- **Cabinet**: a second IR (**IR B**) and **Mix A/B** (without IR A, IR B blends with the built-in model);
  **Mic Pos** (centre → edge of the cone: darker) and **Mic Dist** (less proximity bass, an early reflection).
  At the defaults the cabinet sounds exactly as before.
- **Power amp section** in Distortion for all models: **Power** (power-tube saturation), **Sag** (supply sag, adds to the
  model's own), **Resonance** (speaker / output transformer resonance ~90 Hz). Off by default — old presets unchanged.
- **Interface scale** 80 / 90 / 100 / 110 / 125 % (settings button → Interface scale), remembered.
- **CPU load** in the status line (orange from 60 %, red from 80 %).
- **8 new Showcase presets** (90 in total): Wah Shred Lead, Auto Wah Funk, Harmony Lead (E minor), Chorus Clean,
  Phaser Doom, Jet Flanger Riff, Studio Rhythm (mic), Tremolo Dream.

### Changed
- **Factory presets upgraded** with the new pedals where it fits the style:
  - leads (Doom Lead, Doom Hall Lead, Modern Lead, Solo Ping-Pong Hall, Alt Lead Delay, Arena Lead, Whammy Octave
    Lead): a compressor before the drive for sustain and even notes, plus a touch of power amp (Power / Sag);
    **Arena Lead B** adds a harmony third (E minor);
  - rhythms (Doom Rhythm, Tight Chug, Thrash Rhythm, Classic Heavy, Crunch Rhythm, Grunge Wall, Modern Metal A/B,
    BFG Rhythm / Lead): power amp section (Power, Sag, Resonance) for a tighter, springier low end;
  - cleans (Clean Verse, Clean Arpeggio, Dotted Eighth, Clean Compressed, Clean to Crush): a compressor; Clean Verse
    and Clean Arpeggio also get a chorus;
  - Cold Wave Clean: a real chorus instead of the pitch-LFO trick; Shoegaze Wash and Blackgaze: chorus;
  - Stuck Wah Lead: a real Wah pedal instead of the EQ peak;
  - Full Rig: Compressor, Wah, Harmonizer and Modulation added (off), as a starting point.
- The settings button opens a menu: Audio / MIDI device and Interface scale.
- About: shorter, version and GitHub link only.

## [0.4.2] - 2026-10-31

### Added
- **Looper** (LOOP button in the header, or a MIDI footswitch), up to 60 s, after the guitar chain (drums are not
  recorded into the loop):
  - one button: Record → Play → Overdub → Play; from Stop — Play. **Stop**, **Undo / Redo** of the last overdub,
    **x2** (double the length), **Clear**, **Save WAV** (`Documents\GuitarTX\Recordings\Loops`), Level;
  - with the drums playing the loop snaps to bars: pressed a little late (up to 15 % of a bar) — the recording
    still starts / ends on the downbeat, otherwise it waits for the next one; the length is a whole number of bars;
  - without drums the first loop sets its own length and the tempo (1 / 2 / 4 / 8 bars), and the drums start
    exactly with the loop ("Drums start / stop with the loop");
  - the loop seam is crossfaded with the continuation of the recording (no click), overdub layers are merged
    in the background without gaps;
  - footswitch gestures: press — main action, double press — stop (or cancel a recording that just started),
    hold 2 s — clear. MIDI: **Looper**, **Looper stop**, **Looper undo**, **Looper clear**. Space in the looper window.
- **Amp models** in Distortion (new **Model** knob): **Modern** (the previous sound, default — old presets sound
  exactly the same), **American** (5150 / Rectifier: more gain, scooped mids, power-amp sag), **British**
  (JCM800: mid push, softer second stage, touch-sensitive), **Doom Fuzz** (Big Muff-style silicon fuzz, endless
  sustain, deep mid scoop), **Tight** (djent: low end cut before clipping, bright attack). Levels are matched
  between models. Factory presets Sludge Fuzz, Drone Wall, Funeral Doom (Doom Fuzz), Djent Tight, Tight Chug
  (Tight), Thrash Rhythm, Scooped 7-String (American), Classic Heavy, Crunch Rhythm (British) use them.
- **8 Showcase factory presets** (82 in total), each with A/B snapshots: Rectifier Wall (American), Plexi Crunch to
  Lead (British, overdrive boost on B), Fuzz Cathedral (Doom Fuzz + octave down + 808, Freeze pad on B), Djent Laser
  (Tight + sub sine, whammy with LFO trill on B), Demon Machine (Chaos and divider in parallel, synced stutter on B),
  Whammy Riser (octave rise on every attack, random-step LFO on B), Ambient Freeze (clean, octave up in parallel,
  9 s hall, Freeze on B), Industrial Glitch Rig (Chaos bitcrush + tempo-synced glitch).
- **LISTEN takes** are saved to `Documents\GuitarTX\Recordings\Listen` (the last 30): listen back, analyze
  again with **File...** (opens this folder), or send a take that was analyzed wrong.

### Changed
- **New main window header** (compact fixed-size window, 980×720; nothing gets cut off and the preset field no
  longer stretches):
  - top row: the app icon (click — About: version, GitHub link, license), presets in the centre — ‹ › and a fixed-width name with the style / folder tag
    and the "modified" mark; icon buttons for Browse and Save, Save As / Delete in the ▾ menu, A/B as one switch;
    on the right Tuner, MIDI and Audio settings;
  - **stage strip** under it: Input knob | **REC** (time, DI / Wet, menu) | **LOOP** (state, bar progress,
    Undo / Redo; click — looper window) | **DRUMS** (play / stop, tempo, pattern; click — drum window) | Output knob;
    the IN / OUT level meters sit next to the knobs, Master is in the MAIN CHAIN row;
  - **MIDI, LOOP, DRUMS, Tuner and the preset library open and close with the same button** (highlighted while
    open); **a click on the preset name opens the library** (right-click — the quick list);
  - vector icons, sharp at any screen scale.
- **Looper, Drums and MIDI windows** redesigned in the same style: sections as cards, round transport buttons,
  icons; buttons, lists, check boxes and bar sliders look the same everywhere. MIDI Learn buttons are grouped
  (Presets / Tools / Drums / Looper).
- **EQ**: the frequency response graph is back — a full-width strip under the knobs (in the wide window all knobs fit
  in one row, and the graph used to live in the free space of the last row).
- **LISTEN with a real guitar**: note detection is tuned on a Karplus-Strong guitar model (power chords, palm
  mutes, ringing open chords, hammer-ons / pull-offs, slides, ±15 ms human timing, noise and hum):
  - palm mutes right after an accented chord are no longer lost (local median threshold instead of the mean);
  - hammer-ons and pull-offs (no pick attack) are found by the pitch change;
  - a ringing chord no longer produces false notes (beating is told apart from a new note);
  - the threshold no longer depends on the single loudest attack (the first note after silence).
  On the test set: 2 wrong steps out of 192 (v0.4.1: 22).

## [0.4.1] - 2026-10-25

### Added
- **LISTEN** (drum window, or a MIDI footswitch): play your riff from the downbeat (1-2 bars, twice is fine), stop
  playing — after 2 s of silence the riff is analyzed: notes (spectral flux), tempo and grid (1/16 or triplets),
  accents and rests. The tempo is set and a matching beat starts (at the next bar if the drums are playing):
  kick in unison with the riff, snare and cymbals by style, toms in the riff's rests. Esc cancels.
- **File...** / **Last DI**: the same analysis from a WAV / AIFF / FLAC file or the last DI recording.
- **FOLLOW**: the drums start with your first note and keep pulling tempo and timing towards your playing
  (phase-locked loop on the guitar attacks, round-trip latency compensated). Works for steady playing within
  ~30 % of the set tempo.
- **Generate** by style — Doom, Sludge, Thrash, Blast, Djent, Metalcore, Industrial, Nu-Metal, Rock — with
  **Density**; every click is a new 2-bar variant. With **RIFF** on, generation follows the last analyzed riff.
- **Vary**: mutates the current pattern (kick moves, ghost notes, hat subdivision, open hat), the backbeat stays.
- **Fills**: Fill every 2 / 4 / 8 loops (default 4), generated from the current pattern in the chosen style
  (snare rolls, tom runs, doom tom hits, blast rolls), a crash on the next downbeat; **New fill** for another one.
  The grid shows the fill while it plays.
- MIDI: **Drums LISTEN**.

### Fixed
- MIDI window: the **Learn** buttons for actions (Next / Previous preset, Tuner, Record, Snapshot A/B, Tap tempo,
  Drums) were cancelled about 30 ms after the click, so nothing could be learned. The 15 s Learn timeout now lives
  in the MIDI controller and works for both the window and right-click Learn; the button that waits for MIDI is
  highlighted and the window shows what is being learned.
- MIDI input: **Note On / Off** now work as switches and can be learned (many DIY controllers — Arduino via
  Hairless MIDI — send notes, not CC); before, notes were dropped silently. Other messages are shown in the
  MIDI window as "(not used)", so you can see what arrives.
- **New MIDI inputs are enabled automatically** when they appear (a loopMIDI port for Hairless MIDI created
  after the first start, a controller plugged in later); an input you turned off stays off.
  MIDI window: **Inputs ▾** turns inputs on / off directly.

### Changed
- **Hold mode** ("on while pressed, off when released") now also works for Snapshot B, Tuner, Record, Drums play
  and LISTEN (hold to listen, release to analyze), not only for pedal On/Off. Switch the mode with **Mode** or a
  double-click on the row in the MIDI window, or in the right-click menu of a pedal. Mode names are clearer:
  "Toggle (press on / press off)" and "Hold (on while pressed)".

## [0.4.0] - 2026-10-25

### Added
- **Drum machine** (DRUMS button, ▶ next to it plays / stops):
  - 8 tracks: Kick, Snare, Closed Hat, Open Hat, Low Tom, High Tom, Crash, Metal (industrial anvil hit);
  - synthesized kits **Doom** (big 808-style kick, roomy snare), **Metal** (tight clicky kick, dry crack snare)
    and **Industrial** (driven kick, crushed snare); **your own WAV / AIFF / FLAC** on any track (▾ next to the track);
  - per track: Mute, Level, Tune (±12 semitones), Decay, Pan; click on the track name to preview;
  - step sequencer up to 32 steps, grid 1/16, 1/8T, 1/16T, 1/32; hit / accent / ghost notes, drag to paint, swing;
  - 14 factory patterns: Click, Doom Half-Time, Doom March, Doom Shuffle, Double Bass, Thrash Skank, Blast Beat,
    Breakdown, Djent Groove, Machine Gun, Industrial Stomp, Nu-Metal Bounce, Tribal Toms, Rock Basic;
    your own patterns (Save... / Delete) in `%APPDATA%\GuitarTX\Patterns`;
  - a new pattern picked while playing starts at the next bar; Closed Hat chokes Open Hat;
  - drums bypass the guitar chain and the master compressor: they are in the output and in the Wet recording,
    the DI stays dry; a preset change does not interrupt them. The drum state is saved with the session.
- **Global tempo** 40–300 BPM with Tap (drum window). **Glitch: Sync** — divisions follow the global tempo.
- MIDI: **Drums play / stop**; **Tap tempo** now sets the global tempo (and Glitch pedals without Sync).

## [0.3.3] - 2026-10-25

### Added
- **Glitch** pedal (stutter / glitch / freeze) for noise breaks:
  - **Stutter** — the first beat plays and is recorded, then repeats on the grid while the pedal is on;
    **Ramp** makes every repeat shorter (the "speed-up" before a break);
  - **Glitch** — every grid step gets a random action: repeat, reverse, half / quarter slicing, octave up,
    drop or live; **Chaos** sets how often and how wild;
  - **Freeze** — holds the sound endlessly (grains from a captured fragment), you play on top; after switching off
    it fades out over **Fade**; switching on again while it still sounds grabs a new chord;
  - **BPM** 40–240 with a **Tap** button, **Division** 1/2 … 1/64 incl. triplets, **Mix**, **Tone** (low-pass on the
    effect), **Level**; repeats are exactly on the grid, edges are crossfaded (no clicks).
- **MIDI Tap tempo**: a CC button that taps the BPM of every Glitch in the chain (Learn: Tap tempo).
- **6 new factory presets with Glitch** (74 in total): Doom Freeze, Stutter Breakdown, Glitch Machine, Freeze Pad,
  Stutter Lead, Broken Tape; Glitch on snapshot B in Drone Wall and Funeral Doom (Freeze), Stomp Sub (stutter),
  Glitch Stairs (glitch slicing). Full Rig gets a Glitch pedal (off). 39 factory presets now have A/B.

### Changed
- Footswitch modes renamed: **Toggle** (each press switches) and **Hold / Latch** (on while the CC is ≥ 64:
  with a momentary switch it is "hold to stutter / freeze", with a latching one a normal on/off).
  Saved MIDI settings keep working.

## [0.3.2] - 2026-10-22

### Added
- **Preset browser** — Browse button next to the preset name:
  - search by name, category, folder and tags ("lead delay", "808", "A/B"), Esc clears;
  - groups: All, Favourites, every factory category, User presets and each user folder;
  - **tags**: factory presets are tagged automatically from their chain (clean / crunch / high-gain, rhythm / lead,
    pitch, sub, chaos, delay, reverb, ambient, A/B); user presets get the same plus **your own tags** (Tags...);
  - **favourites** (click the star): shown first in the browser and at the top of the quick preset menu;
  - **folders** for user presets (New folder..., Move to...), subfolders of `%APPDATA%\GuitarTX\Presets`;
  - **import / export** of `.gtxpreset` files; an imported name that already exists gets a number ("Name 2"),
    files that are not GuitarTX presets are skipped;
  - double-click or Enter loads; the current preset is highlighted.
- Quick preset menu (click on the name): Favourites on top, user presets grouped by folder.

### Changed
- **All 46 original factory presets reworked** with the effects that did not exist when they were made:
  - an EQ after the cabinet in every distorted preset, matched to the style (Doom weight, tight metal,
    thrash scoop, nu-metal low end, djent click, lead mid push, clean sparkle);
  - **snapshot B** in 23 of them (30 factory presets with A/B in total): rhythm -> lead with delay and reverb
    (Doom Rhythm, Tight Chug, Thrash Rhythm, Classic Heavy, Crunch Rhythm, Grunge Wall…), pitch tricks on B
    (Doom Divider and Metalcore Breakdown dive on every hit, Machine Rhythm octave trill, Robot Ring random notes,
    Whammy Squeal sweeping LFO, Djent Tight / Scooped 7-String / Grind Gate octave down, Drop Chug squeal),
    Clean Verse -> heavy chorus, Industrial Crush -> "radio" break, Black Metal Tremolo -> atmospheric part;
  - leads got delay and reverb where they had none (Doom Lead, Doom Lead Scream, Whammy Octave Lead, Bitcrush Lead);
  - chorus-like shimmer (Pitch LFO) on Clean Verse, Cold Wave Clean, Clean Arpeggio, Shoegaze Wash;
  - levels re-balanced; the Cabinet stays on Auto everywhere, so your own IR keeps working.
- **EQ curves**: `<` / `>` buttons step through the factory curves, the name opens the list.
- User presets are tracked by file: presets with the same name in different folders no longer mix up;
  Save writes back into the preset's folder, Save As saves into the current folder.

### Fixed
- Cabinet: the line under the buttons showed the previous state after turning **Model** (e.g. "Built-in 4x12 Modern"
  while Vintage was selected). Loading an IR now switches Model to **Auto** so the IR is actually heard;
  long IR names are cut with "…" (full path in the tooltip).

## [0.3.1] - 2026-10-21

### Added
- **Recorder** — REC button in the header: two WAV files of equal length, **DI** (dry guitar, mono, before the tuner
  and Input gain) and **Wet** (what you hear, stereo). 24-bit or 32-bit float, folder `Documents\GuitarTX\Recordings`
  (changeable). Disk writing runs in a background thread.
- **Re-amp** — menu next to REC: a DI file plays instead of the guitar through the current preset and the result is
  recorded (2.5 s of tail after the end of the file for delay / reverb).
- **Snapshots A/B** — A / B buttons next to the preset name: two sets of knob values and pedal On/Off for the same chain
  (rhythm / lead). Instant switching, saved in presets and the session. Right-click: copy to the other snapshot.
  Switching without edits does not mark the preset as modified.
- **Pitch LFO** — cycles the pitch: Sine, Triangle, Square (octave trill), Saw Up, Saw Down, Random, Random Steps
  (semitone-quantised), Rate 0.05–20 Hz, Depth ±24 st, Retrig (each pick attack restarts the cycle).
- **EQ curves** — 16 factory EQ curves in the EQ panel (Tight Metal, Doom Weight, Thrash Scoop, Nu-Metal Low,
  Djent Clank, Lead Push, Mix Ready, Fizz Killer, Telephone, AM Radio, Cocked Wah…), the active one is shown by name.
- **Clear IR** button in the Cabinet — back to the built-in cabinet model.
- **20 new factory presets (68 total)**:
  - *Top Picks* (most with A/B snapshots): BFG Rhythm / Lead, Modern Metal A/B, Clean to Crush, Nu-Metal Drop A/B,
    Eternal Hybrid, Thall, Arena Lead;
  - *Insane*: Octave Machine Gun, Random Robot, Air Raid Siren, Dive Bomb Loop, Seasick, Glitch Stairs, Helicopter,
    Black Hole, Broken Radio, Slayer Scream, Stuck Wah Lead, Deathcore Abyss, Infinite Feedback.
- MIDI actions: **Record start/stop** and **Snapshot A/B** (MIDI window -> Learn).
- **App icon** — guitar pick with a clipped waveform (exe, window, taskbar); small sizes are drawn
  separately with a bolder line so the icon stays readable at 16 px.

### Changed
- MIDI window: two rows of Learn buttons.
- Factory preset categories: Top Picks and Insane go before Utility (Program Change numbers of Tone Match Template
  and Full Rig moved to the end of the list).

## [0.3.0] - 2026-10-21

### Added
- **MIDI control** — expression pedals, footswitches and preset changes from any MIDI controller.
  - **MIDI Learn**: right-click any knob or switch -> *MIDI Learn*, then move a pedal / knob (CC).
    Value 0-127 maps over the full parameter range. Mappings follow the effect type, not the preset:
    an expression pedal on *Pitch: Position* works in every preset that has a Pitch.
  - **Footswitch On/Off** for any pedal: right-click the pedal's title -> *MIDI Learn: On/Off*.
    **Momentary** (each press toggles) or **Latching** (>= 64 on, < 64 off) per mapping.
  - **Program Change N** selects preset N+1 in the preset list (factory first, then user).
  - CC actions: **Next preset**, **Previous preset**, **Tuner on/off** (fire on press).
  - **MIDI window** (MIDI button in the header): enabled inputs, last received message,
    list of mappings (remove, switch mode, clear all), Learn buttons for actions.
  - Mappings are saved with the session settings. All MIDI inputs are enabled on first run.
- MIDI input selection in Audio Settings.

## [0.2.2] - 2026-10-21

### Added
- **Built-in cabinet models** — the Cabinet works without an IR file: 4x12 Modern, 4x12 Vintage, 2x12 Open,
  1x12 Combo (new **Model** knob). **Auto** (default) uses the loaded IR, otherwise 4x12 Modern —
  factory presets now sound right straight after install. Models are loudness-matched; Cab Level works without an IR.
- **EQ** — parametric equalizer: Low Cut, Low shelf, two peaking bands (Freq / Gain / Q), High shelf, High Cut, Level,
  with a live frequency-response graph.
- **Delay and Reverb tails spill over** when the pedal is switched off: repeats and the reverb tail ring out naturally;
  processing stops once the tail has died away.

### Changed
- Default window height 820 px; the effect panel scrolls if it does not fit.
- Factory preset levels re-balanced for the built-in cabinet (cleans closer to the distorted presets).
- Full Rig includes EQ (off).

## [0.2.1] - 2026-10-21

### Added
- **Delay** — Digital / **Tape** (darker repeats, saturation, wow & flutter) / **Ping-Pong** (repeats alternate left-right).
  Time up to 2 s (glides like tape when changed), Feedback up to 95 %, Tone and Low Cut inside the loop,
  Mod, Mix, and **Duck** — repeats get quieter while you play and bloom in the gaps.
- **Reverb** — 8-line feedback delay network: **Room / Plate / Hall**, Decay (RT60 0.2-20 s), Pre-delay,
  Size, Damping, Low Cut, Mod (no metallic ringing), Mix, Duck. Fully decorrelated stereo tail.
- **27 new factory presets (48 total)** for alternative rock, nu-metal, industrial, extreme and metal —
  e.g. Thrash Rhythm, Metalcore Breakdown, Drop Chug, Virtual Drop -5, Whammy Squeal, Machine Rhythm,
  Robot Ring, Black Metal Tremolo, Swedish Buzzsaw, Grind Gate, Blackgaze, Funeral Doom, Grunge Wall,
  Shoegaze Wash, Clean Arpeggio, Dotted Eighth.
- Factory presets are grouped into categories in the preset menu
  (Doom, Metal, Nu-Metal, Industrial, Extreme, Alt Rock, Clean & Crunch, Utility).

### Changed
- Levels of factory presets balanced against each other; clean presets louder (Cabinet level, needs an IR loaded).
- Full Rig includes Delay and Reverb (off).

## [0.2.0] - 2026-10-21

### Added
- **Pitch** effect — octaver / whammy / pitch-drop:
  - Shift -24...+24 semitones, works with **chords** (power chords down to drop-A): delay-line shifter
    with correlation-aligned splices; accuracy within ~3 cents, 8-28 ms delay of the shifted signal.
  - Modes: **Static** (whammy Position 0-100 %), **Dive** (every hit dives from the original pitch to Shift
    over Time — the signature pitch-drop), **Rise** (every hit scoops up from Shift to the original pitch).
  - Sens (attack threshold), Mix (dry / shifted), Tone (low-pass on the shifted signal), Level.
- 3 new factory presets (21 total): Octave Down Doom, Pitch Drop Hits, Whammy Octave Lead; Full Rig now includes Pitch.
- Integration tests (`tests/`, CMake option `GUITARTX_BUILD_TESTS`), run in CI on every build.

## [0.1.2] - 2026-10-20

### Added
- **Tuner** (TUNER button, Esc to close): note + octave, cents needle, frequency in Hz.
  - YIN pitch detection, accurate to < 1 cent from drop-A on 7/8-strings (27.5 Hz) up to ~1.5 kHz.
  - Mutes the output while open (both lanes); can be switched off.
  - Adjustable reference A4 = 430...450 Hz. Mute and A4 are remembered between sessions.
- **11 new factory presets** (18 total):
  Doom Divider, Doom Lead Scream, Djent Tight, Sludge Fuzz, Drone Wall, Clean Compressed,
  808 Hybrid, 808 Square Grind, Industrial Crush, Tone Match Template, Full Rig.
- Factory presets can now set the Master compressor (Djent Tight, Drone Wall, Clean Compressed, ...).
- CMake build (`CMakeLists.txt`) next to the Projucer project; JUCE is downloaded automatically.
- GitHub Actions: Windows x64 build on every push; zip + SHA-256 are attached automatically to a published release.
- `CHANGELOG.md`, issue templates (bug report / feature request).

## [0.1.1] - 2026-10-17

First public release.

- Reorderable effect chain (drag & drop, click-free rebuilds) and parallel lane.
- Effects: Noise Gate, Overdrive, Distortion (2-stage, 4x oversampling), Cabinet (IR),
  Tone Match, Sub 808 (pitch-tracked sub: Sine / Square / Divider), Chaos.
- Master compressor + lookahead limiter.
- Factory and user presets (`%APPDATA%\GuitarTX\Presets`).

[0.2.2]: https://github.com/gdtoxic/GuitarTX/compare/v0.2.1...v0.2.2
[0.2.1]: https://github.com/gdtoxic/GuitarTX/compare/v0.2.0...v0.2.1
[0.2.0]: https://github.com/gdtoxic/GuitarTX/compare/v0.1.2...v0.2.0
[0.1.2]: https://github.com/gdtoxic/GuitarTX/compare/v0.1.1...v0.1.2
[0.1.1]: https://github.com/gdtoxic/GuitarTX/releases/tag/v0.1.1
