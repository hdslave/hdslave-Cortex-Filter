# hdslave Cortex Filter

**Downloads** · [SP-16 0.4.2](https://github.com/hdslave/hdslave-Cortex-Filter/releases/download/sp16-v0.4.2/CortexFilter-0.4.2-SP-16.zip) · [MPC Sample 0.5.1](https://github.com/hdslave/hdslave-Cortex-Filter/releases/download/v0.5.1/hdslave-Cortex-Filter-MPC-Sample-v0.5.1.zip)

**Current release 0.4.2**. Warm Kick, Warm Toms and Wire Hats add three filter presets for drums.

> **Work in progress.**

**A stereo 3D Z-plane morphing filter cube and filter sequencer as a CLAP effect for the Akai MPC Sample.**

<table>
  <tr>
    <th width="25%">MPC Sample</th>
    <th width="48%">macOS and Windows · CLAP</th>
    <th width="27%">SP-16 · freesp16</th>
  </tr>
  <tr>
    <td align="center"><a href="docs/cortex-filter-screen.webp"><img src="docs/mpc-loop.webp" alt="Cortex Filter 3D morphing cube and waterfall screen running in hdslaveOS"></a></td>
    <td align="center"><a href="mac-clap/assets/desktop-preview.webp"><img src="mac-clap/assets/desktop-loop.webp" alt="Cortex Filter morphing cubes and filter response during playback"></a></td>
    <td align="center"><a href="docs/cortex-sp16.webp"><img src="docs/cortex-sp16-loop.webp" alt="Cortex Filter on SP-16. Dragging inside the morph cube changes the filter response."></a></td>
  </tr>
</table>

## Annotated control guides

[MPC Sample](docs/control-guides/mpc/README.md) · [SP-16](docs/control-guides/sp16/README.md)

[![Cortex Filter on MPC Sample with callouts for its controls](docs/control-guides/mpc/overview.webp)](docs/control-guides/mpc/README.md)

> **Desktop CLAP version (macOS & Windows):** A separate desktop CLAP build with all MPC screens on one interactive panel lives in [**`mac-clap/`**](mac-clap/) (`cd mac-clap && ./install-macos.sh`).

Built for the Akai MPC Sample running [Melodee](https://github.com/keremimo/melodee-sample) / [hdslaveOS](https://github.com/hdslave/hdslaveOS) (64-bit ARM Linux, Cortex-A55). Hosts list it as **hdslave Cortex Filter** (id `com.hdslave.cortex-filter`). Inspired by classic "filter cube" morphing filters (E-mu's Z-plane filters and Rossum Electro-Music's Morpheus module), eight complex filters sit at the corners of a 3D cube while **Morph (X)**, **Freq (Y)**, and **Transform (Z)** smoothly navigate anywhere inside it. All cubes, filters, and factory sequences are original designs.

Since 0.2.0 it brings the full module workflow to the MPC: each **filter** in the 64-filter bank stores its own cube, axis offsets and ranges, fade-in/out times, per-side levels, and distortion (with Transform routable to distortion). A built-in **filter sequencer** steps through filter lists and commands (Pause, Halt, Bumper, Fade Time Scale) triggered by host clock divisions, the envelope follower, gate parameters, or the screen.

In **Melodee 0.7 and hdslaveOS 0.7**, Cortex Filter renders a live rotating 3D cube, a 3D frequency-response waterfall, axis/level meters, and dedicated filter-editing and sequence-programming pages (see [The screen](#the-screen)).

**Version 0.3.0** upgrades the audio DSP and cube voicing for smoother, fuller, more playable sound at under 3.5 % of one
A55 core in the worst distorted case: per-sample linear interpolation of the SVF and mix coefficients across the 8-frame
control steps (matching per-sample filter design to within 0.3 dB on modulation artifacts), re-staged in-filter
distortion with a linear-core soft knee that stays clean under 0 dB and never collapses in level up to +70 dB (plus
state rescaling across −30 dB and post-distortion smoothing through trailing low-pass bands), seamless same-cube filter
morphing in sequences (no mute dropouts on Acid Steps) with smoothstep fades on cube changes, a quadratic smoothed
envelope follower curve, high-Emphasis peak compensation on resonant LP/HP cubes, and re-voiced cubes (de-stacked
tenors in Vowels, low-passed modal Resonators with musical Qs, non-crossing Shepard Swirl, active mid-cube Harmonic
Comb, non-colliding Acid Twins, and stronger baseline levels).

**Version 0.3.1** completes the envelope-trigger fix at the top of Trig Level: at 96 kHz and over with slow
Env Attacks, 0 dB could still never fire, and it fires there now. It also refuses absurd song positions from a
host and keeps the filter design's rate constants per thread. The sound is otherwise 0.3.0's to the bit.

**Version 0.3.3** keeps the envelope follower right through silence. hdslaveOS lets a quiet effect sleep (it is not
run at all, so it counts no time): the follower stopped where it was, so Env Trigger stopped re-arming and the next
sound started the point from the stale envelope. Now, while the follower is still falling and something reads it,
the plug-in asks hdslaveOS to keep running it (see [Cost](#cost)). The sequence lets it sleep: it takes the song's
place and tempo from the transport when it wakes. For a Stop or a Play in a rest it needs an hdslaveOS that runs a
sleeping effect for the block in which the transport starts, stops or jumps (being added to hdslaveOS; earlier
builds miss them, and the sequence then runs off the song's grid until the next Play heard). The sound is otherwise
0.3.2's to the bit.

**Version 0.3.4** counts what the song passed while the effect was not run. hdslaveOS from 0.8.3-hdslave.4 (not
released yet) counts in CLAP's `steady_time` every frame a plug-in is not run for: asleep, bypassed, its track frozen
or empty. It also tells the song's loop while Song plays inside its loop brace. On waking, the effect moves on by
those frames as if it had run every block. The sequence steps by the Inc, Dec and Reset clocks the song passed (in
order; a gap of more than 256 of them is cut short by whole laps of the sequence, which lands on the same step for
one clock alone, or for two on a sequence without Pauses, Halts or Bumpers). The LFO is where it would be (free, or
synced with the song stopped; to the bit while its count of steps adds up exactly in a double, which is hours).
Filter changes' fades and the glides are not moved on: they go on from where they were.
- **After a sleep**, hdslaveOS runs the effect for the block in which the transport starts, stops or jumps, so
  before that block only the tempo can have changed. It lands for the song playing on (patterns), the loop going
  round, a locate back and a Stop during a rest, and at a tempo changed in the rest too: the loop's ends and the place
  a Stop holds tell where the song had got to. Following MTC, the song's own pace before the rest is followed, so its
  speed trim does not read as a locate. Still off:
  - a tempo change and then a locate back in the same rest;
  - a rest in which the tempo changed more than once, with the song ending up behind where either tempo told would
    have taken it (nothing tells when the tempo changed, so the clocks are counted at the tempo the effect fell asleep
    at; a Stop after any number of tempo changes lands);
  - following MTC, a rest begun less than a second after the song started, jumped or changed tempo, or one in which
    the trim moves the song more than a 32nd note off its pace before the rest: running slow, the sequence ends up
    ahead by the clocks in between.
- **Bypassed, frozen or its track emptied**, it may have missed anything. It counts only what the waking transport
  bears out: the song played on (at the tempo it was left at or the one now), the loop went round at that block, or
  the song stopped at the place the host holds. Otherwise it counts nothing, and the song's place takes it on as in
  0.3.3.
- **Which of the two it was**, the effect tells by counting its quiet as hdslaveOS's idle gate does: sound in its input
  before a block or in its output after one, a value set, the page used, the transport changed, or its own call to be
  kept running restart the count, and only 10 seconds of it let the gate sleep it. A gap begun sooner was not a sleep;
  a bypass, freeze or emptied track begun after 10 seconds of that quiet is taken for one. The gate's count also
  restarts for two things the effect cannot see (a Stop and a Play taken inside one block, and the host's All Sound
  Off when a project opens or a track's engine or plug-in changes): a bypass begun within 10 seconds of one may be
  taken for a sleep too.

In 0.3.3 a loop going round, a locate back or a Stop during a rest left the sequence behind, and the LFO stood still
while the effect slept. On a host whose `steady_time` stands still while the effect is not run (every hdslaveOS
build before 0.8.3-hdslave.4), it behaves as 0.3.3. Also fixed in 0.3.4, always awake too:
- a song place that steps back a little (less than a 64th note: a swung tick, the speed trim, a plug-in two tracks
  share) no longer fires a clock twice;
- Env Trigger with Trig Level at its −48 dB floor no longer fires in silence (it fired every 16 frames).

The sound is otherwise 0.3.3's to the bit.

**Version 0.3.5** adds the SP-16 build and its editor below, on 0.3.4's engine, so one version runs on both
instruments. On the MPC the page and the sound are unchanged: every fingerprint hash holds.

**Version 0.3.6** brings the SP-16 build up to `sp16plugins` 0.2: `org.sixteen.screen/2` with dirty rectangles and
coalesced `request_redraw` (while keeping `org.sixteen.screen/1` for older hosts), `clap.remote-controls` with all 12
six-encoder pages and `suggest_page` on tab or list-bank switches, optional `clap.timer-support` (40 ms while awake),
and paired `GESTURE_BEGIN` / `PARAM_VALUE` / `GESTURE_END` output events for single-parameter card drags and
dual-parameter cube drags. The engine, presets, parameters, saved state and MPC page are untouched (every fingerprint
hash holds).

**Version 0.3.10** makes a block that runs while a state or preset loads take all of its values (a state's settled) or
none of them, on the MPC and the SP-16. On the MPC a preset picked while the effect runs loads on the main thread as
the audio thread runs blocks; hdslaveOS loads a state only into a copy of the plug-in it has just opened (a user
preset, a project, an undo), before its first block. Up to 0.3.9 a state's load published its values and only then
asked for the settle, so a block in between took them gliding and the settle came a block late; and a block could take
part of a preset if a page edit or a flush had left the values marked changed. Now a load writes its values while a
count is odd and makes it even after them; a block takes them only from an even count that did not move while it read
them, and settles when a state's count is newer than the last it took. A preset still glides to its values, as before.
A test build with a hook runs a block at each step of a state's and a preset's load (one partway through the values),
with and without a value waiting, and finds the same output, to the bit, as when that block runs before the load or
after it (with a value waiting, possibly before that value too). The desktop build's copy of 0.3.4 has the same fix
(its own test, `load_test`, run by `build-macos.sh`; the Windows build does not run it).

0.3.10 also makes a state's filters and sequences part of the same load: a block that runs while a state loads hears its
bank with its values, or neither. Up to 0.3.9 the bank went into the filters the sound reads slot by slot, before the
values, so a block in between heard the new filters under the old values. No block runs then on the MPC (above); a
desktop host or the SP-16 may load a state into a running effect. Now the plug-in keeps two banks: the one the page, the
host's filter names and a saved state use, which its main thread edits, and the one the sound reads. A state's load, and
a page input (Copy, Restore, a sequence's steps), writes the first while the load count is odd; a block copies it only
from an even count that did not move while it copied, together with the values, and otherwise leaves both for a later
block. It looks at the bank's flag only after the count, so a load that ends just before the count is read is taken with
its bank. A host's edit-filter values (Cube to XForm>Dist) still go into both at once, on the thread that runs the
sound; a flushed one also has the next block copy the bank again, in case a host flushed from another thread while a
block copied. A state saved straight after a load is the state loaded, bank and all, with no block in between. The test
build's hook now also stops a state's load partway through its bank and after it, a page input once its writes are made,
and each block after it has read what is waiting, where a whole load may run: a state with filters of its own loads with
nothing, a flushed value or a page edit (Restore) waiting, a page Copy is heard whole, and a page edit to the bank must
reach the sound at all. The values' fix alone fails 29 of these checks; six broken variants of the fix fail too (the
bank taken unchecked or its flag read before the count, the values taken only with mainChanged, a page input uncounted
or its bank edit dropped, the copy without the sequences). The copy (about 1,550 values, twice) runs only in the block
that takes a bank edit; across `tools/bench.sh`'s eight cases a block costs from 387 instructions fewer to 251 more than
the build before the two load fixes, `8a767a2` (worst 133,343 against 133,715, typical 55,756 against 55,739, standing
still 39,142 against 38,891). The
desktop build's copy of 0.3.4 has the same change. Every fingerprint hash holds; 0.3.10 has not been run on the MPC or
the SP-16.

On the SP-16, 0.3.10 also plays the same sound, to the bit, in 30% to 75% fewer instructions a callback than the
build before that change, with its left and right in NEON written by hand ([Cost](#cost)). The MPC's build takes
the part of that change that is not NEON (a level's gain kept while its dB stands still, a design put straight where
the control step reads it): across `tools/bench.sh`'s eight cases its block then costs 149 (standing still) to 5,438
(distorted) instructions fewer than with the load fixes alone (worst 129,041 against 133,343, typical 54,841 against
55,756, standing still 38,993 against 39,142), and every fingerprint hash holds. Against release 0.3.9 itself,
0.3.10's block is 1,900 (typical) to 16,075 (distorted) instructions shorter in those eight cases (worst 129,041
against 137,445, typical 54,841 against 56,741, standing still 38,993 against 41,747).

**Version 0.4.0** adds six cubes to the sixteen, for kinds of filter the bank had none of: a low pass to a high pass
through a notch (Low To High), a band cut out (Band Stop), steep edges that keep only the lows or only the highs and
are open in between (Steep Wall), one band of an equaliser (Peak Sweep), bands an octave apart (Octave Bank) and a
loudspeaker in its box (Speaker Box). The factory's bank has them as they are in F33 – F38 and six ways of using them
in F39 – F44 ([Cubes](#cubes), [Factory filters](#factory-filters)); F45 – F64 stay empty for your own, and Copy on
the page now starts there in a fresh bank. Nothing that was there moves: the first sixteen cubes, F01 – F32, the
sequences and the presets sound as they did (each of the 129 fingerprint hashes holds on the MPC and on the SP-16;
38 new ones cover the new filters). A project saved by 0.2.0 or later carries its bank and keeps it, F33 – F44 empty
or its own (the host test loads a state saved by 0.3.10's release build, finds them as saved and saves it again to the
same bytes); a 0.1.0 project saved no bank and opens with the factory's, as it always did, so it finds the new filters
there. What changes for a project that was there before:

- the edit filter's Cube has a range of 22 where it had 16, so a knob bound to it or motion recorded on it, in a host
  that keeps those scaled to the range, lands on other cubes ([Cubes](#cubes));
- **Restore** on F33 – F44 now puts the factory's new filter there, where it emptied the slot ([Filters](#filters));
- a project saved by 0.4.0 that uses the new cubes, opened in an earlier version, plays Chord Bank in their place, and
  keeps that if it is saved there.

The SP-16 editor's background is darker. The desktop build's copy, which stood at 0.3.4 with 0.3.10's load fixes, is the
same 0.4.0 now: the new cubes, the sleep and speed work since, and a host that loads a state is told that its values
moved. On this Mac it gives the 129 older scenarios the same output, to the bit, as the copy before it; its host and
load tests pass on macOS, and its Windows build has not been run.

The new cubes cost what the cubes there were cost: Peak Sweep is one band, Low To High and Band Stop two, Steep Wall
six, Octave Bank and Speaker Box seven, as the costliest of the first sixteen. For what was there, a block of
`tools/bench.sh`'s eight cases takes 2 to 64 instructions more than 0.3.10's on the MPC (worst 129,105 against
129,041), and on the SP-16 a callback of the 25 scenes takes from 3 fewer to 54 more than 0.3.10's object (the
costliest scene 103,799 against 103,793; `tools/sp16-audio.sh`, the same sound in all 25). The new cubes' levels are set by
measurement against the others (`tools/levels.sh`, `tools/balance.sh`); nobody has listened to them yet, and 0.4.0
has not been run on the MPC or the SP-16.

## Donate

If you'd like to support the work on these plug-ins, you can donate at [ko-fi.com/hdslave](https://ko-fi.com/hdslave).

## hdslave plug-in license

You may use these plug-ins to make, perform, record and sell music, including paid client work, without royalties or credit to hdslave. You may share complete, unchanged official releases for free with their notices intact. Selling the software, including it in a paid product or subscription, or distributing a modified version requires prior written permission from hdslave. Third-party components keep their own licenses. [Full plug-in license](LICENSE.txt).

## SP-16 effect editor

In DriftOS 0.0.4-alpha and later, tap **+ ADD** in TRACK MENU’s Device Rack, choose **PLUGIN** in SELECT FX and select **Cortex Filter**. For a send or master effect, press **SEND** or **MASTER** in the rack editor, select an empty device and press **FX**. In freesp16 and in builds released as hdslaveOS-SP16, choose **Plugin** in an FX1, FX2, Send or Master slot instead. The effect opens on its Cube page. Drag in the cube to change Morph and Frequency, or use the six parameter cards and the matching encoders. Tap the response plot on Cube to switch between time history and the morph landscape. Page tabs lead to the filter bank, sequence, triggers, modulation and output. Swipe a list to browse, then tap its selected row to edit. The selector turns and presses work on the active page. In DriftOS’s Device Rack, Cortex opens inside the chain: tap the outward arrows for the full-size view, and **BACK** returns to the same device. In earlier builds, released as hdslaveOS-SP16, **Back** returns to the slot’s wet/dry control and **EDITOR** reopens Cortex. Older hosts use **SLOT MIX** to leave the editor.

The Linux desktop test build is `build/CortexFilter.clap` from `./build.sh`. With the freesp16 ARM toolchain, `make sp16` produces `build/sp16/CortexFilter.clap` for the SP-16 Plugins directory. Both use the same CLAP ID and project state. The editor uses Barlow on its touch controls, licensed under the SIL Open Font License in `licenses/OFL-barlow.txt`.

The download is `hdslave-Cortex-Filter-freesp16-0.4.0.zip` in [release 0.4.0](https://github.com/hdslave/hdslave-Cortex-Filter/releases/tag/v0.4.0). Unzip it on your computer and copy `CortexFilter.clap` from it into `Plugins/` at the root of the USB stick the app starts from, the plug-in folder every app on the stick shares. Copy that file, not the whole `Plugins` folder: on a Mac, **Replace** would delete your other plug-ins (builds made before 2026-11-28 read `freesp16-data/freesp16/Plugins/` instead). The object is ARMv7-A, softfp, glibc 2.13, and it needs only `libm` and `libc`. It implements `sp16plugins` 0.2 (`org.sixteen.screen/2` with dirty rectangles and `clap.remote-controls`, keeping `org.sixteen.screen/1` for v1 hosts). The host tests, the editor's included, pass on it under qemu-arm as a Cortex-A9 (`make sp16-test` in freesp16's toolchain image `sp16-toolchain:gcc11-egl`), its sound is held to the bit there by `tests/fingerprint-sp16.txt` (`make sp16-fingerprint`), and `sp16plugins-check --unit` passes with 0 failures and 0 warnings. It has not been run on a unit yet.

The 0.3.8 source build keeps clocked filter sequences running through quiet passages so the selected filter and fade are ready as soon as input returns.

In 0.3.9 the editor draws its text, wordmark and cube at their own size for hosts that show its 780 × 285 screen one canvas pixel per panel pixel, as DriftOS’s full-size view does. An edit made on the page, a filter-bank field or a sequence step included, now marks the plug-in's state as changed once the gesture ends, so the host's next project save keeps it.

In 0.3.10 the editor's plot, text and meters are laid out on the panel's own pixels and a paint takes fewer instructions; the sound takes 30% to 75% fewer instructions a callback and gives the same samples; and a state or preset that loads while the effect runs is taken whole ([Cost](#cost)).

In 0.4.0 the bank has six more cubes and twelve more factory filters, F33 – F44 ([Cubes](#cubes)), and the editor's background is darker.

In 0.5.1 the SP-16 build (`CORTEX_SP16`) leaves out what only the MPC uses: `melodee.screen/1` and the page drawn for it. A tap on a tab asks for its encoder page every time, the tab already shown included. A tap on the plot, on a list's row or on Inc, Dec or Reset still counts when the finger drifts up to 25 pixels, and Seq names Encoder 1 where it said K1. The sound and every other pixel are 0.4.2's.

To create a stick ZIP after building, use a local [sp16plugins checkout](https://github.com/hdslave/sp16plugins).
The ZIP is `build/CortexFilter-<version>-SP-16.zip`. It holds what is dragged into the stick's `Plugins` folder: `CortexFilter.clap`, and the `CortexFilter` folder with the SP-16 guide, its pictures and the licences in `docs/`. The script stops if the binary or the text names the MPC's screen.

```sh
tools/package-sp16.sh /path/to/sp16plugins
```

## Signal flow

```
in (stereo) ──► Drive (soft saturation) ──► the filter: its cube, up to 7 bands in series, at the point
                                              Morph (X) · Freq (Y) · Transform (Z)
                                              moved by:  the knobs (glided by Glide)
                                                         + the LFO (three axes, phase-spread)
                                                         + the envelope follower (the input's level, or the sidechain's)
                                              each axis then scaled by the filter's gain and moved by its offset
                                              (or Transform's sum driving the distortion instead)
                                              Spread: the left and right channels at two points on Morph
                                              each side's distortion inside the bands, then its level
            ──► Mix with the dry input ──► Output ──► a soft limit above full scale (never past 2.0) ──► out (stereo)

the filter heard: Filter's, or the sequence's ◄── Inc · Dec · Reset ◄── clocks on the song's grid, the envelope
                                                                     follower, the Inc / Dec / Reset gates, the page
```

Each corner filter is up to seven bands in series. Each band is a state-variable filter whose low-pass, band-pass and
high-pass outputs are mixed with its input, so one band can be a peak or dip (in dB), a low or high pass, a band pass,
a notch or an all pass, or anything between. Inside the cube the corners' bands are blended (frequency and Q on a log
scale, the mix linearly, a bell's gain in dB) and the filter is built from the blend, so every point is one stable
filter and the morph moves smoothly. The point and the filter are worked out every 8 frames and their coefficients
interpolated linearly per sample across each step; gains glide every sample.

## Controls

| Control | Range | What it does |
|---|---|---|
| Filter | F01 – F64 | The filter heard while no sequence runs (below), and the one the edit filter's controls show. Changing between two filters on the same cube whose settings differ glides smoothly over Enter Fade without muting or clearing the resonant state; changing cubes (or fading between identical settings like Bar Gate) uses a smoothstep dip down over Exit Fade, clears the filter, and comes up over Enter Fade (3 ms each as the factory has them) |
| Morph | 0 – 100 % | X: the cube's first morph |
| Freq | 0 – 100 % | Y: in most cubes it moves the whole shape up or down in frequency (a cutoff knob for it) |
| Transform | 0 – 100 % | Z: the cube's second morph |
| Emphasis | ±100 % | Every band's Q, from half to four times as sharp; widened peaks come down as they widen, and high-Q resonant low/high-pass peaks are level-trimmed above Q = 4 so the level stays controlled |
| Glide | 1 ms – 2 s | How fast Morph, Freq and Transform follow their knobs |
| Drive | 0 – +24 dB | Into a soft saturator before the filter, blended in over its first 6 dB and level-compensated by half its gain; 0 dB is the input untouched |
| Mix | 0 – 100 % | The filtered sound against the dry input; 0 % with Output at 0 dB gives an input within full scale back to the bit |
| Output | −24 – +12 dB | After the mix |
| Spread | 0 – 100 % | Puts the left and right channels at different points on Morph, up to half its length apart |
| LFO Sync | Free, 8 Bars … 1/32 (with triplets) | Free runs at LFO Rate; the rest follow the song's place while it plays (the same part of the song gives the same movement) and run on at the tempo while it is stopped |
| LFO Rate | 0.02 – 20 Hz | The free LFO's rate |
| LFO Shape | Sine, Triangle, Saw Up, Saw Down, Square, S&H, Drift | S&H and Drift draw new values each cycle, the same for the same place in the song |
| LFO Phase | 0 – 360° | How far ahead of Morph's the LFO's phase is on Freq, and twice that on Transform: 0° moves all three together (a line), 90° turns it into an orbit |
| LFO > Morph, > Freq, > Transform | ±100 % | Depth on each axis: 100 % swings it half the axis each way |
| Env Gain | 0 – +24 dB | The envelope follower's input gain; triggers read −48 dB to 0 dB linearly in dB, while axis modulation uses a quadratic curve smoothed over 5 ms for punchy dynamic sweep without bass FM ripple |
| Env Attack | 0.1 – 200 ms | |
| Env Release | 5 ms – 2 s | |
| Env > Morph, > Freq, > Transform | ±100 % | Depth on each axis: 100 % moves it the axis's whole length at full level |
| Env Source | Input, Sidechain | What the envelope follows ([The sidechain](#the-sidechain)) |

The point never leaves the cube: knobs plus modulation stop at its walls. Spread, the LFO and envelope depths and Env
Gain glide over 20 ms, as Emphasis does, so turning them moves the point smoothly. A preset glides in the same way; a
saved state (a project opening) lands at once, so it starts sounding as it was saved.

### The sidechain

Since 0.5.0 Cortex Filter has a second stereo input, **Sidechain**. In hdslaveOS and Melodee 1.1, turn past the
plug-in's last page to **SIDECHAIN** and pick the track that keys it with K1. Then set **Env Source** (the last row of
ENV) to Sidechain: the envelope, with its gain, attack, release, depths and trigger, follows that track instead of the
input. A kick can open the filter on a pad, or step a sequence through **Env Trigger**. Nothing of the sidechain is
heard. With no track picked, the key is silence and the envelope falls.

- Input is the default, and what every project and preset from before 0.5.0 loads as. Its sound is unchanged to the
  bit, and such a project still saves to the same bytes.
- Keyed, the effect does not sleep while something uses the envelope (a depth, or Env Trigger with a sequence on): a
  host puts an effect to sleep by its own input's silence, and the key may still play. While nothing uses it, the
  envelope is held at 0, so a depth or a trigger turned on later starts from there.
- The SP-16 edition has no second input. There the envelope follows the input whichever is set, and the parameter is
  marked hidden.
- The desktop build does not have it yet.

Not yet run on the MPC.

## Filters

A filter is a cube and the settings the module keeps with it. The bank holds 64 (F01 – F64): F01 – F16 are the
first sixteen cubes as they are and F17 – F32 the factory's ways of using them; F33 – F38 are the six cubes added in
0.4.0 as they are and F39 – F44 ways of using those (all below); F45 – F64 are empty for your own. An empty
filter is heard as Null. A project keeps the bank it was saved with, so one saved before 0.4.0 still has F33 – F44 as
it left them, empty or its own (a 0.1.0 project saved none, and opens with the factory's). The **Edit Filter** controls show and change the filter **Filter** picks; choosing another
filter shows its settings. The bank, and every change to it, is saved with the project. Mind that in a desktop host:
the Edit Filter controls are ordinary automatable parameters, so automating one permanently rewrites that filter in
the bank (as turning the module's own controls would), and the rewritten filter is what the project saves.

| Control | Range | What it does |
|---|---|---|
| Cube | Null, the 22 cubes | Null passes the sound untouched (its level still applies) |
| Morph / Freq / Transform Offset | ±100 % | Where the knobs' middle (and no modulation) puts the point: +100 % is the axis's end. With an offset the knobs alone no longer reach the whole axis |
| Morph / Freq / Transform Gain | −9.9x – +9.9x | How far the knobs and their modulation reach, around the middle: 2.0x crosses the axis in half the knob's travel, a negative gain turns it round |
| Enter Fade, Exit Fade | 1 ms – 4 s | How long the filter takes to come in, and to go, when the filter changes; a change takes the old filter's Exit plus the new one's Enter |
| Left Gain, Right Gain | −40 – +40 dB | The filter's level on each side, after it |
| Left Dist, Right Dist | −30 – +70 dB | Distortion inside the filter: the cube's gain is staged before the bands and each band (before any trailing low-pass) feeds a linear-core soft-knee saturator, so how it breaks up depends on the cube. −30 dB is none at all; under 0 dB it only sets the headroom (clean until the signal inside reaches it, with no level jump or state burst across −30 dB); over 0 dB it drives into the saturators with bounded post-makeup so heavy drive stays thick and audible all the way to +70 dB |
| Xform > Dist | Off, On | On: the Transform knob, its modulation and Transform Gain (read as Dist Gain) drive the distortion, 10 dB for every 10 % of Transform from its middle, on top of Left and Right Dist; Transform sits where its offset puts it |

On the page, **Copy** puts the filter into the next empty slot (which Filter then picks) and **Restore** (pushed twice)
puts back the factory's filter for that place, or empties one of yours from F45 on. In a project from before 0.4.0
that is also how F33 – F44 take the new filters in: Restore there puts the factory's, whatever the slot held.

## The sequencer

| Control | Range | What it does |
|---|---|---|
| Sequence | Off, 16 sequences | The sequence that picks the filter. Loading one (or starting the song) starts it at its first step |
| Inc Clock, Dec Clock | Off, 8 Bars … 1/32 (with triplets) | An Inc (or Dec) each time the playing song crosses that grid: on the beat, the same steps for the same part of the song. After a gap (Melodee lets the effect sleep through a rest while the song plays on) or a jump forward it catches up, in order, so the sequence is where it would be had it played through; a jump back (a loop) fires it when the song lands on the grid. A Stop or a Play in a rest is heard if Melodee runs the sleeping effect for that block (see Version 0.3.3), and the clocks the song passed while it slept before a loop round, a locate back or a Stop are counted if Melodee tells the frames slept (see Version 0.3.4) |
| Reset Clock | Off, 1 – 16 bars | A Reset on that grid. Inc and Dec on the same beat come first, so a sequence reset on the bar starts the bar on its first step. It catches up after a gap as Inc and Dec do, and a loop that starts on its grid resets each time round |
| Env Trigger | Off, Inc, Dec, Reset | The envelope follower as a trigger: each time it rises through Trig Level, that input fires; it fires again once it has fallen 6 dB under it (at the −48 dB floor, once it has fallen under the floor: silence never fires it) |
| Trig Level | −48 – 0 dB | |
| Inc, Dec, Reset | Low, High | Gates: each rise from Low to High fires (automation or another host's lanes); Push on the page fires them too |

A sequence is up to 32 steps, each a filter or a command, worked through as the module's manual has it:

- **Inc** and **Dec** move a step on or back, round the end, loading the filter there.
- **Pause**: Inc and Dec do nothing until a Reset, which ends the Pause and moves nothing.
- **Halt**: Inc and Dec do nothing until a Reset, which goes back to the first step.
- **Bumper**: a wall. Inc and Dec never cross it; at the first step it is a Pause already ended.
- **Fade x1/32 … x8**: scales the fades of every change after it (until the sequence starts again).
- **Reset** goes back to the first step (or ends a Pause).

The wheel on the CUBE page steps through the running sequence's filters, past its commands without their taking
effect. The clocks run only while the song plays; a sequence runs only while Sequence picks one with steps in it.

Factory sequences (S01 – S08; S09 – S16 are empty for your own; **Restore** on the page puts a factory sequence back):

| # | Sequence | Steps |
|---|---|---|
| 1 | Lowpasses | the low and band pass filters, to pick from with the wheel |
| 2 | Vowels | the vowels and wahs |
| 3 | Resonators | the combs, bells, plates and chords |
| 4 | Tone Shapers | the phasers, swirls, tubes, tilts and the rest |
| 5 | Acid Steps | eight steps between Acid Twins and its deep and bright filters, for sixteenths |
| 6 | Vowel Talk | Fade x1/4, then the slow vowels with the others |
| 7 | Bar Gate | Gate Tube and Hollow Tube in turn, then a Halt until the next Reset |
| 8 | Up And Down | five filters between two Bumpers: Inc and Dec clocks together make it wander |

## Cubes

Morph is X, Freq is Y, Transform is Z. Cubes keep their numbers forever (a filter stores its cube's number); new ones
go at the end. A host that keeps values scaled to a parameter's range (Melodee's knob bindings and recorded motion)
would read a recorded edit filter Cube differently once the list grows, so adding cubes is a change to make knowingly.
0.4.0 made it: the list went from 16 to 22, so a knob bound to the edit filter's Cube, or motion recorded on it, in
such a host now lands on other cubes than it did. Nothing else moved: a filter's own cube is kept as a number.
Filter's range (F01 – F64) and Sequence's (Off and 16) are fixed for the same reason. A project saved by 0.1.0 opens
with its Cube as the factory's filter for that cube, sounding as it did.

| # | Cube | Morph | Freq | Transform |
|---|---|---|---|---|
| 1 | Low To Band | low pass to band pass | cutoff, 31 Hz – 16 kHz | gentle 2-pole to resonant 4-pole |
| 2 | High To Band | high pass to band pass | cutoff | gentle to resonant |
| 3 | Vowels A E O U | A to E (O to U at the back) | the voice an octave down to an octave up | A/E to O/U |
| 4 | Vowels I U E A | I to U (E to A) | as above | |
| 5 | Phase Drift | a phaser's notches close together to far apart | sweeps them | sharpens them |
| 6 | Harmonic Comb | peaks on every harmonic to the odd ones | the root, 27 – 880 Hz | peaks to dips |
| 7 | Wah Talk | a wah to a three-peak talking mouth | the pedal, 300 Hz – 2.2 kHz | sharper |
| 8 | Bell Tower | ringing harmonics to a church bell's partials | pitch | rings longer |
| 9 | Radio Tuner | full range to a telephone band | moves the band | adds a honk and steep edges |
| 10 | Acid Twins | squelchy resonant low pass to resonant band pass | cutoff | splits the peak in two, a fifth apart |
| 11 | Hollow Tube | uneven notches to harmonic ones | moves them | adds peaks between them |
| 12 | Swirl | five peaks turning like a barber's pole (Shepard sweep: all climb monotonically, fading in at the bottom and out at the top) | shifts them | peaks to dips |
| 13 | Metal Plate | a struck plate's modes to a bar's | pitch | rings longer |
| 14 | Tilt Air | a tone control: dark to bright | shifts it | scoops the mids |
| 15 | Sub Thump | a sub boom to a punchy mid-bass with the boxiness cut | shifts it | resonates |
| 16 | Chord Bank | resonators on a major chord to a minor one | the root, 55 – 440 Hz | rings longer |
| 17 | Low To High | low pass to high pass; halfway the two make a notch at the cutoff, 6 dB down | cutoff, 31 Hz – 16 kHz | adds a resonant peak at the cutoff (either side of the notch, halfway along Morph) |
| 18 | Band Stop | a wide band cut out to one narrow notch | moves the cut, 62 Hz – 8 kHz | splits it into two notches two octaves apart |
| 19 | Steep Wall | only the lows, to everything (the middle is open), to only the highs | the crossover, 100 Hz – 6.4 kHz | 24 dB an octave towards 36 at the end (between, a 24 dB edge with a deepening step after it) |
| 20 | Peak Sweep | one band of an equaliser: a 12 dB boost to the same cut, flat halfway | its place, 31 Hz – 16 kHz | wide to narrow (and 16 dB) |
| 21 | Octave Bank | seven bands an octave apart, leaning from the low ones to the high ones | shifts the bank an octave either way | broad bands to ringing ones |
| 22 | Speaker Box | a small speaker to a large cabinet | scales the box | dull and far to bright and close, with the cone's break-up dip |

Low To High is a multimode filter's sweep, on one band: between its ends the response leans from one side to the other
with a notch moving through it, and its level dips by 6 dB at the middle, as such a sweep's does. Steep Wall is the
other way to go from lows to highs: two steep edges that Morph slides together, each parked at the end of the band
(10 Hz, or 0.45 of the rate) while the other works. The middle of Morph passes the band whole (3 dB down at 20 Hz;
with Transform between its ends up to 1 dB down at 40 Hz) and the ends cut a side of the crossover right out. Its
edges are Butterworth, nowhere above the input, and Emphasis leaves them so: each is three sections at one frequency,
which Emphasis would sharpen together into tens of dB of ringing, at the parked edge too. Steep Wall is the one cube
Emphasis does nothing to.

The cubes' levels are set so moving through one keeps its loudness: the resonating cubes' corners lose about 4 dB
on pink noise, and no point of any cube peaks above +18 dB anywhere up to 0.45 of the rate (`tools/levels.sh` prints
each corner's level and peak; the engine tests hold these at 44.1 and 48 kHz). A band that Freq pushes past 0.45 of
the rate stays there, its peak fading flat over the next half octave, so peaks never pile up at the top. Emphasis at −100 % stays within about 3.5 dB of the cube's level at 0 (4.5 dB on Speaker Box, whose edges soften; Steep Wall takes no Emphasis); at +100 % the
resonant low and high pass cubes get louder, as resonance does (up to about 7 dB on Acid Twins).

## Factory filters

F01 – F16 are the cubes 1 – 16 as they are, and F33 – F38 the cubes 17 – 22. The rest, each within about 1.5 dB of
its cube's loudness on the test loop (Kill Lows aside, which takes the loop's bass away). The two Kills are a half of
Steep Wall each with the Morph knob alone: an LFO, the envelope or Spread that carries Morph past the knob's ends
goes on into the other half, as a filter's Gain lets any modulation do.

| # | Filter | What it is |
|---|---|---|
| 17 | Deep Acid | Acid Twins, Freq −30 %, +6 dB of distortion |
| 18 | Bright Acid | Acid Twins, Freq +30 % |
| 19 | Vowel Crush | Vowels A E O U with Transform on the distortion |
| 20 | Fuzz Wah | Wah Talk, +12 dB of distortion |
| 21 | Wide Sweep | Low To Band, Freq Gain 2.0x |
| 22 | Narrow Band | High To Band, Morph +60 % |
| 23 | Bell Crush | Bell Tower with Transform on the distortion |
| 24 | Phase Invert | Phase Drift, Morph turned round |
| 25 | Slow Chords | Chord Bank, 250 ms fades |
| 26 | Slow Vowels | Vowels I U E A, 250 ms fades |
| 27 | Gate Tube | Hollow Tube, in at once, out over 80 ms |
| 28 | Telephone | Radio Tuner held at the telephone end of Morph |
| 29 | Sub Crush | Sub Thump, +18 dB of distortion |
| 30 | High Metal | Metal Plate, Freq +40 % |
| 31 | Split Swirl | Swirl, clean on the left, +6 dB of distortion on the right |
| 32 | Bypass | Null |
| 39 | Kill Lows | Steep Wall's high side over the whole Morph knob: open at 0, only the highs at 100 % |
| 40 | Kill Highs | Steep Wall's low side over the whole Morph knob: only the lows at 0, open at 100 % |
| 41 | Dirty Sweep | Low To High, Transform +40 %, +9 dB of distortion |
| 42 | Twin Notch | Band Stop with its two notches apart |
| 43 | Ring Bank | Octave Bank with its bands ringing |
| 44 | Driven Box | Speaker Box, +12 dB of distortion |

## Presets

Eighteen factory presets, inside the plug-in: Melodee lists them on the plug-in's PRESETS page (any host with CLAP preset
discovery does). A preset sets every control but the edit filter's: it picks a filter and a sequence from the bank as
it is, and leaves the bank alone. Each one's Output is set so it plays about as loud as the dry input (1 to 2 dB under
it on a loudness meter's weighting, `tools/balance.sh`).

| Preset | What it is |
|---|---|
| Init | Low To Band, still |
| Talking Loop | Vowels A E O U, a one-bar LFO talking across Morph and Transform |
| Phase Drift | The phaser, slowly sweeping (free LFO on Freq) |
| Envelope Wah | Wah Talk opened by the input's level (Env > Freq) |
| Harmonic Swirl | Harmonic Comb, a half-bar triangle LFO on Morph, the two sides apart (Spread) |
| Bell Ringer | Bell Tower with a little Drive, part dry |
| Acid Envelope | Acid Twins, Emphasis up, Drive, the cutoff following the input |
| Radio Drift | Radio Tuner wandering (Drift LFO on Freq and Transform) |
| Wide Space | Swirl orbiting over four bars, the two sides apart |
| Chord Glow | Chord Bank turning between major and minor over four bars, part dry |
| Acid Sequence | Acid Steps on sixteenths, back to its first step each bar, the cutoff following the input |
| Vowel Walk | Vowel Talk on eighths, two bars long, a one-bar LFO on Morph |
| Hit Steps | The resonators, a step on each hit (the envelope as Inc), part dry |
| Bar Gate | Bar Gate on eighths, reset each bar |
| Wander | Up And Down with Inc on quarters and Dec on quarter triplets: a walk between its walls |
| Warm Kick | Acid Twins, a low resonant bump to bring out the knock of a kick and soften its click |
| Warm Toms | Acid Twins, a higher and wider peak for tom fills |
| Wire Hats | Low To Band, a midrange bite with a softer top end on hats |

Warm Kick, Warm Toms and Wire Hats are starting points for individual drum tracks. Each uses a fixed cutoff
and mixes in a little dry signal. Their settings come from comparing half-octave levels in clean and filtered
recordings of the same rhythms. They use the existing cubes and contain no recorded audio.

## The screen

**Version 0.3.2** uses the official `melodee.screen/1` interface. In Melodee or hdslaveOS 0.7, focus Cortex Filter
in a track, bus or master FX chain to see its compact view. The cube tracks the morph position, the graph shows
the filter’s response, and K1–K3 show their assigned values and pickup marks. Push opens the full page with its
eight groups. Shift + Push returns to the chain with the current group’s K1–K3 assignments.
Hosts without this screen interface can use the CLAP parameter list.

- **CUBE**, the main display. On the left, the cube in 3D, swaying slowly while sound runs through it: the filter's
  point glowing (the right channel's in magenta when Spread splits them), its trail, the path the LFO will take
  (dotted), lines dropped from the point to the back walls, and the eight corners lit by how much of each the filter
  takes. Above it, as the module shows them: F, M and T (D when Transform drives the distortion), the knobs and
  modulation summed on each axis before the filter scales them, and each side's input, distortion and output meters
  (green, yellow from −6 dBFS, red past full scale; the distortion's red once its saturators bend). On the right, the
  filter's response (20 Hz – 20 kHz, −36 to +18 dB) in 3D: in **TIME** view the last moments of it, newest in front,
  receding into the past; in **MORPH** view the whole Morph axis at the current Freq and Transform, with the response
  now lit where it sits. Every response drawn is worked out from the same numbers the sound uses, and the tests hold
  the sound to it within 0.05 dB. The wheel loads the next filter in use (with a sequence running, the sequence's next
  filter), Push changes the view, K1-K3 turn Morph, Freq and Transform.
- **FILTER** edits the filter Filter picks, with **Copy** and **Restore** at the end.
- **SEQ** programs the sequence Sequence picks: seven of its steps round the cursor, the one playing marked (P or H
  while it waits). The wheel moves along the steps; Push edits one (the wheel picks a filter, a command, Insert Step,
  which puts a Pause before it, or Delete Step; Minus / Plus jump eight; Push sets it); after the steps, **+ Add Step**
  adds the filter Filter picks. The MPC's **ERASE** key deletes the step in hand (0.5.0; on a host that offers the key,
  as hdslaveOS and Melodee 1.1 do), and **Restore** (pushed twice) puts the factory's sequence back. K1-K3 turn Sequence,
  Inc Clock and Reset Clock.
- **TRIG**: the sequencer's clocks and triggers, with the sequence's steps beside them as squares. Push on Inc, Dec or
  Reset fires it (and asks Melodee to run the sound, so a sleeping effect takes it); a press the sound has not taken
  within half a second is dropped, not fired later.
- **KNOBS, LFO, ENV, OUT**: the controls, the cube small beside them with the response under it.

The header names the filter heard and the sequence's place (its step, or −P− and −H−, and a Fade scale other than x1),
lit yellow for a moment by each trigger. While no sound runs (and the envelope follower has fallen silent) Melodee
lets the effect sleep:
the cube and meters settle, and the page shows where the knobs put the point. The CORTEX lettering ripples one pixel
to either side on a 3.84-second loop. The O holds a clockwise spiral planet with a glint traveling around its ring. Both
move while anything else on the page does or the song plays, and for 4 seconds after the page opens, an input, a knob
or the sound stopping; then the title rests and the page asks Melodee for no paints until something changes. Changes made
on the page show at once; a K1-K3 turn shows once Melodee passes it to the plug-in. MORPH view's landscape still
catches up with a change while the sound sleeps.

On a list the controls are those of hdslave's other pages: the wheel moves a row; Push edits it (the wheel then changes
it: a choice a step, a knob 1/128, 1/1024 with Shift; Push again leaves); Minus / Plus change group (while editing,
move the value a sixteenth); K1-K3 turn the cursor's row and the two under it, with Melodee's takeover. Hold Shift
for these.

## Cost

Instructions a 128-frame block takes, from `tools/bench.sh` (callgrind, the MPC's 1.8 GHz in-order core at about one
instruction a cycle):

| Case | Instructions | Share of one A55 core |
|---|---|---|
| Worst: a seven-band cube, both sides apart, a fast LFO on all three axes, the envelope, Drive | about 129,000 | 2.7 % |
| The same with the filter's distortion on both sides | about 151,000 | 3.1 % |
| The same distorted, Acid Steps stepping every sixteenth | about 88,000 | 1.8 % |
| Typical: a five-band cube moved by the LFO | about 55,000 | 1.1 % |
| Standing still | about 39,400 | 0.8 % |

On the SP-16 build, reusing identical band settings and skipping the distortion curve when both channels are within
its linear range reduced average instructions per 128-frame block by 1.9% with a slow LFO, 3.8% in the moving
seven-band case, 9.6% with distortion, 4.8% with Acid Steps, and 4.4% with the cube standing still. These counts
compare the ARMv7 plug-in with `18679c0` under Cortex-A9 QEMU, over 750 CLAP process calls per case at 48 kHz.
Physical SP-16 callback timing remains unmeasured.

Since 0.3.10 the SP-16's object also plays in fewer instructions and touches less of the processor's first-level
caches, with the same sound to the bit. Its compiler keeps a float vector's arithmetic out of NEON registers on
ARMv7, so the pairs that carry left and right through the bands had become scalar code a lane at a time, working on
copies of the coefficients on the stack, in a loop unrolled once for each count of bands; and the filter's design
rounded through the C library's `nearbyint` up to three times a band. Now:

- a control step's frames run in NEON written by hand (`Engine::runStep`): the same sums and products in the same
  order, a band at a time over the step's eight frames, the coefficients and state read and written where they
  live, one loop for every count of bands;
- the design rounds with the one instruction that rounds as the thread does, blends the cube's corners in NEON,
  keeps a level's gain while its dB stands still, and puts a side's coefficients straight where the control step
  reads them, with no copy kept beside them;
- a band's setting at the cube's eight corners lies on one line of the data cache, where it lay across two; the
  branches seldom taken (a filter changing, a load) are laid away from the code every control step runs; and the
  page's meters and the host's quiet check look at four samples at a time;
- NEON on this processor always rounds to nearest and flushes denormals to zero, so the plug-in reads the thread's
  mode at each call and takes these paths only when it is that mode, as DriftOS sets its audio thread; in any other
  mode it plays through the scalar code.

The counts are for one process call of 64 frames at 44.1 kHz with the loop playing, as DriftOS calls an insert, under
Cortex-A9 QEMU against the toolchain's glibc 2.13 sysroot, compared with `989f5cd` (`tools/sp16-audio.sh`). A line is
32 bytes of an L1 cache (1,024 lines each for data and for code):

| Scene | Instructions | of them in the C library | Data lines touched | Code lines touched |
| --- | ---: | ---: | ---: | ---: |
| Init | 20,555 → 14,288 | 2 → 1 | 149 → 146 | 318 → 294 |
| Talking Loop | 198,805 → 61,518 | 52,885 → 16,938 | 330 → 224 | 952 → 462 |
| Wide Space (left and right apart) | 185,574 → 70,219 | 67,098 → 24,934 | 283 → 204 | 843 → 478 |
| Chord Glow | 169,707 → 41,872 | 29,194 → 1 | 317 → 212 | 903 → 405 |
| Acid Sequence | 117,011 → 48,277 | 40,135 → 15,662 | 264 → 216 | 776 → 535 |
| A cube standing still | 37,771 → 19,760 | 1,479 → 1 | 167 → 154 | 381 → 294 |
| Seven bands, both sides apart, everything moving, Drive | 274,158 → 97,109 | 103,218 → 34,726 | 342 → 234 | 1,000 → 505 |
| The same with the filter's distortion | 324,573 → 103,793 | 115,410 → 34,727 | 340 → 234 | 989 → 528 |

Every one of the 25 scenes measured (the fifteen factory presets and ten settings made to cost, or to reach a
corner of the code) takes fewer instructions in every callback, from 30% fewer (Init) to 75% (Chord Glow), and all
25 give the same output samples from both objects. What is left in the C library is mostly the LFO's sine and the
envelope's logarithm, which stay calls because only the library gives the library's bits; that sysroot's library
does its arithmetic in software, so those calls weigh more here than they may on a unit. In the mode a thread
starts in, which DriftOS's audio thread is not in, the object plays through its scalar loop: the same samples
again, every scene 0.5% to 27% shorter than before (the design's and the control step's share).

The model also runs each cache with only the plug-in's own callbacks in it, which shows what does not fit even
undisturbed. The old object then missed its code about 1,300 times a callback on Talking Loop and 1,600 on the
seven-band scene (its loops, unrolled for each count of bands, did not sit together in a four-way cache); now about
30 and 240. Its data fits either way: under one miss a callback in every scene now, as in most before (the two
stepping scenes had 14 and 40). These figures move with where the object, the C library and the stack happen to
lie, and one went the other way: Hit Steps' code misses (4 to 80 a callback). A unit's caches also hold whatever
else the sampler runs between calls, and none of this is a time: physical SP-16 callback timing remains unmeasured.

Since 0.3.10 the SP-16 editor is also drawn for a screen shown one canvas pixel to one panel pixel:

- the response plot has a sample for every pixel column (204 across, where the MPC page's 112 were stretched), each
  on the row its exact response rounds to;
- tab names and list rows are centred in their boxes, a heading and the small text beside it share a baseline, a
  sequence step's number and name do too, every card label is one size, and each meter follows its name at one
  distance;
- a list that reads the same is not painted again while sound moves the plot beside it.

A paint also takes fewer instructions. The counts are guest instructions for one render call of the ARMv7 plug-in
under Cortex-A9 QEMU against the toolchain's glibc 2.13 sysroot, with sound running and a paint every 40 ms, compared
with `5482b1a` (`tools/sp16-paint.sh`):

| Paint | `5482b1a` | of it in the C library | Now | of it in the C library | Pixels handed to the host |
| --- | ---: | ---: | ---: | ---: | --- |
| Cube page | 1,884,070 | 731,571 | 948,756 | 21,292 | 117,127, unchanged |
| Cube page, left and right apart | 2,294,564 | 1,090,064 | 1,047,530 | 25,545 | 117,127, unchanged |
| Filter page (a list) | 1,265,061 | 447,228 | 453,394 | 24,824 | 116,522 → 67,263 |
| Seq page, a sequence running | 1,319,179 | 456,367 | 536,773 | 26,551 | 116,522 → 85,735 |
| A card dragged on the Cube page | 2,632,875 | 1,107,754 | 1,323,557 | 40,294 | 178,720, unchanged |

The library's share was rounding (`floorf`, `lroundf` and `ceilf`, about 7,300 calls on a Cube paint) and a `log10`
for each of the plot's columns; a paint no longer makes those. That sysroot's libm does its arithmetic in software,
so how much of the share a unit gets back depends on its own C library. Outside the library a Cube paint is 20%
shorter and a Filter page's 48%. Physical SP-16 paint timing remains unmeasured.

The page's input and output meters are worked out only while Melodee paints the page.

Since 0.3.3 the effect does not sleep while the envelope follower is still falling with an Env depth or Env Trigger
set: it asks Melodee to keep running it, so the follower falls as it would while sounding. Until what it follows is
under −100 dB, a rest then costs what the table says (silence costs as much as sound) instead of nothing: about
1.2 seconds after a full-scale sound at the default Env Release, about 23 seconds at the longest (at most about
3.1 % of a core meanwhile, the worst case above). With the follower at rest or unread it sleeps as before, a
sequence running or not. hdslaveOS itself keeps the effect awake for the 10 seconds of its reported tail after a
sound, so on the MPC this only adds time at the longest Env Releases (a fall over 10 seconds: Env Release above about
0.87 s). The follower is not settled on waking instead, as the sequence and the LFO are: it falls a sample at a time
in floats, and no closed form gives its roundings, so only running it keeps the sound to the bit.

The left and right channels run side by side in one vector register, through a loop unrolled for the cube's band
count (on the MPC; on the SP-16 through `runStep` above). While the point moves, the filter is worked out again every 8 frames, with polynomial `exp2` and `tan`
(accurate to about 1e-6) and the corners blended four at a time, and its SVF and gain coefficients are linearly
interpolated per sample across each 8-frame step; standing still, neither runs. That keeps modulation artifacts
within 0.3 dB of per-sample filter design (`-98.1 dB` on a 3 Hz vowel sweep and `-83.0 dB` on a 20 Hz resonant sweep,
`tools/artifacts.sh`).

A frame of the CUBE page takes about 576,000 instructions (about 0.32 ms) on Melodee's screen thread in TIME view,
about 662,000 in MORPH view while the point moves (its landscape follows a few slices a frame), at most about 30
frames a second while it moves. The FX-chain strip costs about 333,000 instructions per moving frame in the same bench.
While nothing else moves, only the title is drawn again: a frame every 60 ms, about
18,300 instructions each (about 0.02 % of a core), for the 4 seconds it stays awake; then none, and none while the page
is out of view.

## Build and test

Needs Docker with a Linux arm64 context (Melodee's `colima-melodee` and its `melodee-builder` image by default).

```sh
./build.sh          # build/CortexFilter.clap, then the tests, the sound's fingerprint, demo renders and screen pictures
./build.sh bench    # build/bench
./build.sh sanitize # the tests and fingerprint scenarios under AddressSanitizer and UBSan
tools/bench.sh      # instruction counts (Melodee's melodee-profiler image)
tools/levels.sh     # each cube's corner levels and loudest peak
tools/balance.sh    # how loud the presets, cubes, Emphasis and Drive are against the dry input
tools/artifacts.sh  # what the 8-frame control steps add to a tone under a moving filter (against a step every frame)
```

- `tests/engine.cpp` checks the engine from the inside: the cubes' data, the blend, every point of every cube stable at
  three rates and both ends of Emphasis, the levels, the response maths against textbook filters and against the
  filter's own measured impulse, the LFO (shapes, rate, in step with the song, stopped, jumps, phase spread), the
  envelope follower, Glide, Spread, the walls, Mix 0, mono, the limit, the times at 44.1, 48 and 96 kHz (LFO rate,
  Glide, envelope release, the gains' 20 ms, the synced LFO), texts at the units' edges reading back to themselves,
  the page without a host (and its MORPH
  landscape: whole after a new cube, caught up within four frames of a move), the presets; the sequencer's rules
  (Inc and Dec round the end, Pause, Halt, Bumper, a Bumper or Halt first, Fade, the wheel past commands, steps put in
  and taken out), its clocks on the song's grid (none at the start, Inc before Reset on the same beat, stopped and
  started again; after a gap while the song plays on, short or long, across Resets or not, where a run throughout
  lands; a loop one Reset long resetting each time round; a jump back firing only onto the grid; the frames a host
  says it did not run, in blocks of 128 and 100 frames, landing on the step and the trigger count of a run throughout
  with the song playing on, its tempo changed, a Stop, a locate back and the loop going round, and the LFO on its
  place, to the bit free and synced while playing; and the review's cases: a host place 0.3 % slow or fast of its
  tempo over rests of 10 and 40 beats, a locate back by 1.5 beats after a 200 s rest, two tempo changes then a Stop, and, not a sleep, a Stop in a
  60 s gap counted and seven loop turns not; a place jittered by 0.002 beat a block firing each boundary once), the
  envelope trigger at its floor silent in silence, the gates' rising
  edges, the envelope as a trigger, the fades' times and their scaling; the filters' settings (Null giving the input
  to the bit, each side's gain, offsets and gains moving the point, Transform > Dist sounding as the plain filter at
  its bottom, distortion on one side leaving the other to the bit, bounded on loud
  noise); the factory's bank; and the review's fixes,
  each against its failure: the right side correct after Spread goes to 0 and back across a cube change, an infinite
  and a NaN input sample leaving every output a number and the sound back within a second, Drive leaving 0 dB without
  a click on a loud tone, and a cube change while a resonator rings dipping to silence with no burst.
- `tests/host.cpp` loads the plug-in through the CLAP API: description and ports, every parameter's text there and
  back, state (and older, foreign and cut-off states; 0.1.0's Cube loading as its factory filter; the bank and the
  sequences saved and loaded back to the byte, a sequence programmed on the page; a state loaded into a running
  plug-in sounding to the bit as one loaded before activation, and a block run at each step of a state's or a preset's
  load, through a test build's hook, taking all of its values (a state's settled) or none of them, to the bit, also with
  a flushed value still waiting), presets as preset discovery lists them (the edit
  filter's controls showing the filter each picks); the measured response
  against the screen's for every cube at several points, Emphasis settings and three rates (within 0.05 dB); the
  Butterworth low and high pass measured with no help from the plug-in's maths; a vowel's formant peaks; the same
  output to the bit in blocks of 1, 3, 8, 64, 128, 333, 1024 and 4096 frames, the sequencer running (clocks, the
  envelope, a gate, edit filter changes); Mix 0 giving the input back to the bit;
  a mono input, no input, the same buffers in and out; random settings changed every 64 frames on loud noise staying
  finite and under 2, then ringing down to nothing; a sequence after a rest asleep sounding as with the rest played
  through, and a loop one Reset long sounding the same each pass; Melodee's idle gate modelled block by block
  (asleep after its reported tail's 10 seconds under −100 dB, woken by input, by the plug-in's own request, and for
  one block by a transport start, stop or jump; `steady_time` counting the frames slept and bypassed, and the song's
  loop told): Vowel Walk sleeping through 14-second rests with a Stop and a Play from the top in one, a Play, a tempo
  change, a locate forward and a loop going round onto its Reset, and with Reset Clock Off the song playing on, a loop
  going round, a locate back, a Stop, and the loop going round or a Stop after a tempo change, each sounding a second
  after the rest as with every block run; bypassed while it sounds, the song playing on and a Stop landing too; off
  with the host as it was (no wake on the transport, `steady_time` still while asleep); 0.3.3's sound with
  `steady_time` still; and off, as the limits left, after a tempo change and then a locate back in one rest, and a
  locate back in a bypass; its count of quiet as the host's: a sleep after one input sample just over −100 dB still
  landing, and kept awake by the loop's turns or the falling follower then bypassed, no sleep taken (the same with
  that sample before the bypass or not, a plain Stop in it landing); a free LFO, and one synced with the song
  stopped, through a rest; Env Trigger stepping a sequence through rests
  and Env > Morph's follower sounding to the bit as with every block run, the effect sleeping again once the follower
  is under −100 dB, and a plain filter sleeping as before; the page's presses dropped when stale or after a
  stop, reset or deactivation; and the page (its title moving for 4 seconds and then resting with no paints asked
  for, woken by an input or the page opening, the graphs
  follow the sound and the knobs, drawing a new frame every 40 ms of playback, its controls set the values the host hears, the wheel
  loading filters, an edit kept in its filter, Copy and Restore, a step edited on SEQ, Inc pressed on TRIG asking
  for the sound to run, MORPH view catching up by itself while the sound sleeps; a page edit and the host's own value
  for one parameter in one block or flush, the host's played and the page's never told). It writes the presets through a test loop to
  `build/demo-*.wav` (`demo-dry.wav` is the loop itself, `demo-every-cube.wav` sweeps each cube in turn) and the page
  to `build/screen-*.png`.
- `tests/fingerprint.cpp` renders 170 fixed scenarios (each preset, each of the first sixteen cubes at three points,
  random settings changed as it plays, other rates, other block sizes, the song stopping and jumping under a synced
  LFO; from 0.2.0 the factory's filters F17 – F32 at three points, a sequence under the stopping and jumping song,
  gates and the envelope moving a sequence, the edit filter changed as it plays; from 0.4.0 the factory's filters
  F33 – F44 at three points, and two of them with distortion, Emphasis and the LFO moving as they play) and hashes every
  output sample against `tests/fingerprint.txt`: work meant to keep the sound, such as a speed-up, must leave every
  hash as it is. The other block sizes must also hash as 128 frames do, whatever the file says. A change meant to change the sound updates them with `make fingerprint-update` (inside the build
  image).

It has also been opened by Melodee's own CLAP host (hdslaveOS's `clap_check`: an effect, 46 parameters, stereo
in and out, 18 presets, plays and restores its state) and its page drawn by Melodee's `--melodee-plugin-screen`
(the wheel loading filters, K1 picking a sequence, SEQ, FILTER and TRIG naming their K1-K3). It has not yet been run
on the MPC.

## Install

Copy `build/CortexFilter.clap` to `Melodee/Plugins/hdslave/hdslave Cortex Filter.clap` on the card, then
add it to a track's effects. It needs only libc and libm, glibc 2.35 or newer (the MPC has 2.39).

Copy `assets/picker.png` beside it as `hdslave Cortex Filter.png`: hdslaveOS 1.1 shows it in the Plug-ins picker. Other hosts
ignore it.

## Credits

- The screen's type: Departure Mono, copyright 2022–2024 Helena Zhang, SIL Open Font License 1.1
  (`licenses/OFL-departure-mono.txt`); its glyphs are rasterized into `src/ui/font.h`.
- The screen extension's headers, `src/melodee_screen.h` and `src/sample_screen.h`, are from Melodee by Kerem Kiliç (Ellic Studio), MIT.
- The SP-16 screen extension headers (`third_party/sp16plugins/sixteen/screen.h` and `screen-v1.h`) are from `sp16plugins`, MIT (`licenses/MIT-freesp16-sdk.txt`).
- CLAP headers: MIT license, `third_party/clap/LICENSE`.
- The vowel formants are the standard published tenor values (five formants' frequency, level and bandwidth).
