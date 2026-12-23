# Notes for coding agents

**hdslave Cortex Filter** is a stereo 3D morphing filter effect with a filter bank and filter sequencer: a CLAP plug-in for the Akai MPC Sample. It is made to run in hdslaveOS, the hdslave fork of Kerem Kiliç's Melodee. Its CLAP id is `com.hdslave.cortex-filter`, and it builds to `build/CortexFilter.clap`.

## Read the workspace guide first

On the author's machine, this repository sits in one folder beside the other hdslave projects. That folder's `../AGENTS.md` and `../Workflow/` hold the shared workflow:
- building in the Linux VM;
- what hdslaveOS does to plug-ins;
- screen pages;
- reviews;
- publishing, the hub repository and staging for the SD card.

Read `../AGENTS.md`, then `../Workflow/plugins.md` and `../Workflow/host-facts.md`, before you change anything. The rules below hold either way.

## Build and test

- `./build.sh` builds the plug-in in a Linux arm64 container (image `melodee-builder`, Colima VM `melodee`). It runs `make all test`: the host tests in `tests/host.cpp` and the sound's fingerprint. Pass make targets to run others.
- `tools/bench.sh` counts the instructions of a 128-frame block with callgrind. A block is about 4.8 M cycles on one of the MPC's Cortex-A55 cores.
- Check the build's own exit code: `./build.sh | grep …` hides a failure.

## Rules

- **Fixed for saved projects.** Parameter ids, preset keys and choice orders never change once released, because saved projects and presets refer to them.
  - Add new ones at the end.
  - Ranges stay as they are too: the host stores bindings normalized to the range. The one knowing exception is the edit filter's Cube, which grows when a cube is added ("A new cube" below, and the README's Cubes section). The owner chose that for 0.4.0 (2026-12-09) over a second Cube parameter with a fixed range: do not add one unasked.
- **The sound is held to the bit** by `tests/fingerprint.txt`.
  - A refactor or speed-up must leave every hash unchanged. With `-ffp-contract=fast`, even reshaping a loop can change the last bit, so check after every edit.
  - Only a change meant to change the sound runs `make fingerprint-update`, and its commit says which hashes moved and why.
- **Real-time and determinism.** The output is the same at every block size. No allocation, locks or file I/O on the audio thread.
- **Notes** must survive how hdslaveOS sends them:
  - every MIDI event of a block arrives at frame 0;
  - a re-pressed key arrives as on, on, off;
  - CC 120 and 123 arrive at 0 on every channel when the host silences.
- **Commits** are made as `hdslave <111106843+hdslave@users.noreply.github.com>`, with Conventional Commits. Never push, publish or stage for the card without the owner's word.
- **Other agents' work.** Others may be working here. Check `git status` and `git worktree list`, and never edit, commit or reset files you did not change.
- **Names and art.** No trademarked names in the plug-in's names, presets, UI text or art. Art is original; fonts are OFL, with their licences in `licenses/`.
- **Read the README** before you change the sound. It lists the sources, the inferred values and the deliberate deviations. Keep it current: version, costs, and "not yet run on the MPC" until it has been.

## This plug-in

- **It is an effect.** hdslaveOS sends effects no MIDI, so the sequencer runs from the song grid, an envelope trigger and gate parameters.
- **Append only:** cube numbers, bank slots and parameter ids. Id 0 (Cube) is retired, and states saved by 0.1 map it onto Filter.
- **A new cube** goes at the end of `cubeSpecs` and `cubeNames`, and gets a factory filter that is it as it is, in the next factory slot (`plainFilterOf`: a `static_assert` holds that every cube has one, `testLaterCubes` which slot it is): F01 – F16 are the first sixteen, so 0.4.0's six are F33 – F38, after the first sixteen's variations. It grows the edit filter's Cube range, which a host that scales values to the range reads differently (the README says so: keep saying it). Set its corner gains with `tools/levels.sh` and `tools/balance.sh`, give it a case in `testLaterCubes` that reads its purpose off its response and its Freq range, a case in `testResponse` (`tests/host.cpp`) that holds its sound to that response, and add its filters' fingerprint scenarios after every scenario there is, on both devices. Sections that share a frequency (a steep edge) multiply under Emphasis: such a cube sets `fixedQ`, as Steep Wall does, and Emphasis then leaves it alone.
- **The factory's bank may grow, a saved bank never changes.** A state from 0.2.0 on carries its whole bank, so a project keeps the slots it was saved with, whatever the factory puts there later (`tests/state-0.3.10.bin`, saved by that release's build, must load with F33 on as it left them and save back to the same bytes). A 0.1.0 state has no bank and opens with the factory's. Restore on the page puts the factory's filter in a place, so in an older project it brings a later factory filter in. Tests that need a spare filter use F60 on, clear of the factory's.
- **The response curve is exact.** `responseDb` in `src/morph.h` is exact for the filter, and `tests/host.cpp` holds the measured response to it, so the page draws what is heard.
- `tests/engine.cpp` holds the engine-level checks. `tools/levels.sh`, `balance.sh` and `artifacts.sh` measure levels, preset balance and control-rate artifacts.
- Glides and gain smoothers snap once a step no longer moves the float. After a state load, the next block settles them.
- **The sidechain** (0.5.0; `hasSidechain` in `src/params.h`, off in the SP-16 build, whose hosts have no second input). The second input port is only what the envelope follower hears while Env Source is Sidechain.
  - The follower runs over the key before the output is written, as a host may process in place. With Env Source at Input nothing of it runs, and every fingerprint from before 0.5.0 holds.
  - hdslaveOS's gate looks at the main input alone, so while something the sound needs reads the keyed envelope (`Engine::keyUsed`), the engine asks to be run every block (`Engine::keepAwake`): it doesn't sleep. While nothing does, the envelope is held at 0 rather than followed, or a sleep would keep the key's last level for whatever is turned on after it (`testIdleGate`).
  - Env Source is left out of a saved state at its default, so a project from before 0.5.0 saves back to the same bytes. Keep that for any parameter added later.
  - On the SP-16 the parameter is there (the ids stay the same on both devices) but hidden, and ENV has no SOURCE row.
- **Sleep.** hdslaveOS skips a quiet effect's process calls altogether (no transport). Since 0.3.4 the sequence and the LFO catch up on waking: hdslaveOS from 0.8.3-hdslave.4 counts in `steady_time` every frame a plug-in is not run for (asleep, bypassed, its track frozen or empty), so process gives `Engine::slept()` the gap (steady_time minus the last call's plus its frames), the waking block's transport and frames, and whether the gap can only have been the idle gate's sleep (`gated`: the gate's 10 s of quiet first, counted in process exactly as `idle_gate.h` and `plugin_rack.cpp` count it: restarted before a block by a wake, the plug-in's own `request_process` in the call before, a value set (an event, the main thread's), the page's presses, a transport change by `follow_clock`'s 64th-note rule, or sound in the input; after it by sound in the output. Keep that in step with hdslaveOS), before anything else of the block. It steps the control steps, the clocks and the LFO as a run every block would have, up to a place the waking transport bears out: the song's place now, the place before the loop went round (`CLAP_TRANSPORT_IS_LOOP_ACTIVE`, at this block), or the place a Stop holds. Gated, hdslaveOS ran it for any transport change, so a place not borne out is a jump at this block and the clocks are counted to its own frames' place (or, following MTC, its line's pace: `transport()` keeps where the song last started, jumped or changed tempo); not gated, nothing is counted then (0.3.3's behaviour). Limits: a tempo change then a locate back in one rest, more than one tempo change with the song behind both tempos told, a locate in a bypass, MTC's trim moving the song more than a 32nd note off its pace before the rest (or a rest under a second into its line), a bypass taken for a sleep (begun after 10 s of the gate's quiet, or within 10 s of a restart of the host's count the plug-in cannot see: a Stop and a Play inside one block, the host's CC 120/123); glides and fades are not moved on. A host whose steady_time stands still tells no gap: 0.3.3's behaviour. `runClocks()` holds on a step back under a 64th note (jitter, not a locate), so no boundary fires twice. The envelope follower cannot wait (it cannot be settled to the bit afterwards): while it falls with something reading it (`Engine::keepAwake`), process calls `request_process` every block. `testIdleGate` in `tests/host.cpp` models the host's gate block by block (its 10 s span from the reported tail, the transport wake, steady_time through sleep and bypass, the loop; each switchable); `testSlept` in `tests/engine.cpp` holds `slept()` to a run every block.

## The SP-16 editor

`src/screen_sp16.h` draws the SP-16 page: 780 x 285, shown one canvas pixel to one panel pixel by DriftOS (called
hdslaveOS-SP16 until 2026-12-08).

- **Nothing of the MPC's page is in this build** (`CORTEX_SP16`, 0.5.1 on): keep the Melodee extension, `Page`'s
  drawing and what `Screen` draws for it behind `#if ! CORTEX_SP16`. `testSp16Only` (`tests/host.cpp`) looks for its
  text in the object, and `tools/package-sp16.sh` stops on it. There the tests' scripted page input (`PageInput`)
  goes through the SP-16 screen's selector and tabs.
- **A tap may drift.** The panel is resistive: `Editor::drifted` gives a tap 25 px where only a tap does something.
- **No C library maths for every pixel or column.** In the ARMv7 build `std::floor`, `std::lround` and `std::log10`
  are calls into libm, and the old paint made thousands of them. Use `floorInt`, `ceilInt` and `roundInt`, and
  keep logarithms out of the plot (it compares power ratios with a table of thresholds). A few calls a paint are
  left (the meters' four logarithms, the camera's sines).
- **The plot has its own columns,** one for every pixel across it. The page hands each new design to the editor
  through `Screen::ResponseSink`, and its own 112 columns are then not worked out. A `Screen` is drawn by the editor
  or by the MPC page, not by both in turn.
- **Text stands on pixels.** Centre a line in its box with `centred()`, and give text that shares a row one baseline.
  The three sizes have capitals 9, 11 and 16 px high.
- **A paint reports what it changed.** A list is painted again only when what it shows reads differently: `gather`
  collects it into a `ListView`, which is compared byte for byte with the last one. Anything new a list shows must
  go into its `ListView`.
- **Check it** with `tools/sp16-paint.sh`: guest instructions per paint under qemu-arm, and `verify`, which paints
  one instance in parts and its twin whole and compares them on every frame. Its counts run against the toolchain's
  sysroot, whose libm does its arithmetic in software: say so beside any figure, and never as a time on a unit.
  `testSixteenPartialPaints` in `tests/host.cpp` does the twin comparison on four pages, a host-moved value, a
  running sequence and a drag; `testSp16Plot` in `tests/engine.cpp` holds the plot's rows and what is painted from
  them to the exact response.

## The documentation's pictures

`tools/docs-pictures.sh` draws the README's two SP-16 animations and both annotated control guides from the plug-in as
it is. Run it, look at what it made, and commit the result with any change to a page's look, its controls or the
version: a guide says which version it shows. The guides' words live in their README tables and are read from there
into the pictures, so edit them only there. A new parameter or bank needs its table row, and its picture in
`tools/docs-pictures/pages.cpp` and `sheets.py` (which stops when the two lists differ). The pictures of the MPC page
and the desktop panel in motion are screen captures, made by hand.

## The SP-16's sound

The unit's object is ARMv7 with NEON. Its sound is held to the bit like the MPC's, by `tests/fingerprint-sp16.txt`
(`make sp16-fingerprint`): the same scenarios, with hashes of their own because the Cortex-A9 has no fused
multiply-add.

- **The compiler will not use NEON for you.** Without unsafe maths GCC keeps a float vector's arithmetic out of
  NEON registers on ARMv7, so `Pair` and `Quad` (`engine.h`, `morph.h`) become scalar code a lane at a time, with
  every value copied to the stack on the way. `arm_neon.h`'s float compares and negate come out scalar too: write
  those as the instruction (`above`, `atLeast`) or as a turn of the sign bit (`flipped`).
- **NEON by hand, and only where the thread rounds as NEON does.** NEON on ARMv7 rounds to nearest and flushes
  denormals to zero whatever the FPSCR says. `pluginProcess` reads the FPSCR at each call and tells the engine
  (`Engine::roundsAsNeon`): only then does it take `runStep`, the NEON blend and the NEON coefficient steps, which
  then give the scalar code's results to the bit. DriftOS sets its audio thread that way. Any other mode keeps
  the scalar code. The plug-in never sets the mode itself. Moves (copies, zips) round nothing and need no word.
- **The same sums in the same order.** `runStep` works a band at a time over a control step's frames, which changes
  no number: each band's frame is `runBandStep`'s sums and products. VMLA is a rounded product then a rounded sum
  on this processor. Do not regroup an expression to save an instruction.
- **Nothing that moves a number on another processor.** A change whose proof leans on the A9 having no fused
  multiply-add (the early return in `glideTo`) sits behind `CORTEX_NEON32`.
- **No C library call a band or a control step** where an instruction does: `nearest` (VCVTR) for `nearbyint`,
  `wholeCycles` for `floor` and a 64-bit conversion, a frame count under 2^32 made a double as 32 bits. The LFO's sine and the envelope's logarithm are still calls,
  because only the library gives the library's bits.
- **Check it** with `tools/sp16-audio.sh`: the unit's object played as DriftOS plays an insert (44.1 kHz, 64
  frames), with guest instructions for every process call and a model of the A9's two L1 caches. Given two
  objects it compares the second with the first and fails unless every scene sounds the same; name the baseline
  by its SHA-256. `profile` lists the costliest functions and the cache lines a callback touches. Its counts run
  against the toolchain's sysroot, whose C library does its arithmetic in software (and so ignores the
  processor's rounding mode): say so beside any figure, never give one as a time on a unit, and do not compare
  two objects there in a mode that does not round to nearest.
- **Tests.** `tests/sp16_parity.cpp` (in `make sp16-test`) runs an engine on the NEON step beside one on the scalar
  step, and the NEON blend beside the plain one, and compares every bit; the host tests run in both thread modes.
  A new NEON path needs a case there, and a broken copy of it that the case catches. What both of its engines
  share (anything not behind `roundsAsNeon`) it cannot tell apart: that is held by `make sp16-fingerprint` and by
  comparing the object with the one before in `tools/sp16-audio.sh`. The page's meters take their peaks in NEON
  too: `CORTEX_FP_MODE=ftz tools/sp16-paint.sh hashes` against the tree before shows them unchanged.
- **A design goes straight to where a control step reads it.** `Engine::designAt` hands `designAs` an
  `Engine::Into`, which puts a side's coefficients in its lane of `pairTarget` (both lanes while the sides are
  one) and keeps only its levels. When the sides become one again with the left where it was, `tick` copies the
  left lane to the right. `tools/sp16-audio.sh`'s `spread` scenes are there for that path.
- **A line is a line.** `CubeTable`'s corner sets are 32 bytes on 32-byte boundaries, one line of the unit's data
  cache each; keep that when its members change (a `static_assert` holds it). `tools/sp16-audio.sh profile` lists
  the lines a callback touches.
- **Seldom-taken branches say so.** `tick` and `pluginProcess` are several times as long as the instruction
  cache's reach (8 KiB a way), and what runs every time is a small part of them. A branch for a filter change, a
  load or a broken number is written `if CORTEX_SELDOM (...)`, so its code is laid away from that part. It changes
  no number. Do not run two `tools/sp16-audio.sh` or mutant runs at once: they share `build/sp16-audio/run`.
- **Check the layout when code comes or goes, the page's too.** In the SP-16 build `lfoValue` stays a call and `tick`
  starts on 8 KiB, a way of the instruction cache. With the MPC's page out (0.5.1) GCC laid `lfoValue` into `tick`,
  about 500 instructions more in every callback. Where the functions land decides how often their lines push each
  other out: of the five places tried this one had the fewest such misses, in no scene more than 0.4.2.
  `tools/sp16-audio.sh OLD.clap NEW.clap` shows both: the instructions, and "code misses, the plug-in alone in the
  cache".
- **The MPC plays this code too.** Only what sits behind `CORTEX_NEON32` is the unit's alone. The design into the
  lanes, the cube table's order and the hints compile for the MPC as well: `tests/fingerprint.txt` holds its sound,
  but its object and its block's cost change. After a change here run `./build.sh` and `tools/bench.sh` too, and
  give the MPC's counts beside the unit's.
- **Tried and set aside, twice:** the filter's design with four bands to a NEON register. It gave the same designs
  both times. With the registers in an array it took 967 to 1,819 instructions a design against 730 to 1,910 a band
  at a time. With named registers, the divisions done on the lanes where they lie and each series in a function of
  its own it took 846 to 1,611: up to 16% fewer on the seven- and four-band cubes, more on the two-, five- and
  six-band ones, in a longer function. What a band takes from the cube (up to seven blends) and the Emphasis trim
  stay scalar either way, and they are half of a design.

## Release packaging

Every release ZIP includes the full repository `LICENSE.txt` beside the third-party notices, outside signed plug-in bundles. Preserve both when packaging the plug-in for another project.
