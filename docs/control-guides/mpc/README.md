# Cortex Filter controls on MPC Sample

Move through a filter cube, sequence stored filters and route an LFO or the input envelope to its axes.

Interface version **0.5.0**. Use Minus or Plus to change groups. Turn the wheel to select a row and push to edit or execute its action.

[![Cortex Filter on MPC Sample with labeled controls](overview.webp)](overview.webp)

<details>
<summary>Read the image labels as text</summary>

**Move through the filter cube**

| Control | What it does |
| --- | --- |
| Page tabs | Use Minus and Plus to reach the filter bank, sequencer, modulation and output. |
| Morph space | The glowing point shows the filter’s position along the three axes. |
| Morph | K1 moves along the first axis of the selected response cube. |
| Filter slot | This is the stored filter currently selected for editing. |
| Response plot | Push on Cube to switch the plot view. Watch the curve change as the point moves. |
| Transform | K3 moves along the third axis. K2 changes the frequency axis. |

</details>

## Parameter sheets

[Cube through Triggers](#controls-01) · [Knobs through Output](#controls-02)

<a id="controls-01"></a>

## Cube through Triggers

[![Cortex Filter control assignments for Cube, Filter, Sequencer, Triggers](controls-01.webp)](controls-01.webp)

<details>
<summary>Read the image labels as text</summary>

**Cube**

| Control | What it does |
| --- | --- |
| How to use it | Use Minus or Plus to change groups. Turn the wheel to select a row and push to edit or execute its action. |
| K1 · Morph | Move along the cube’s morph axis between filter responses. |
| K2 · Freq | Move along the frequency axis of the current cube. |
| K3 · Transform | Move along the third axis to reshape the filter response. |

**Filter**

| Control | What it does |
| --- | --- |
| How to use it | Filter selects one of 64 stored filters. Edits to the cube, offsets, gains and distortion belong to that slot. |
| K1 · Filter | Select the stored filter to hear and edit. |
| K2 · Cube | Choose the response cube for the selected filter slot. |
| K3 · Morph Offset | Shift the center position of this axis in the selected filter. |
| K1 · Freq Offset | Shift the center position of this axis in the selected filter. |
| K2 · Transform Offset | Shift the center position of this axis in the selected filter. |
| K3 · Morph Gain | Scale travel along this axis. Negative values reverse it. |
| K1 · Freq Gain | Scale travel along this axis. Negative values reverse it. |
| K2 · Transform Gain | Scale travel along this axis. Negative values reverse it. |
| K3 · Enter Fade | Set how long the new filter takes to fade in. |
| K1 · Exit Fade | Set how long the old filter takes to fade out. |
| K2 · Left Gain | Adjust the stored filter’s left-channel output. |
| K3 · Right Gain | Adjust the stored filter’s right-channel output. |
| K1 · Left Dist | Set distortion for the left side of this filter. |
| K2 · Right Dist | Set distortion for the right side of this filter. |
| K3 · Xform > Dist | Switch on to make Transform also vary distortion. |

**Sequencer**

| Control | What it does |
| --- | --- |
| How to use it | Choose a sequence and use its step list to select stored filters. Push a step to edit it. Add Step extends the sequence. |
| K1 · Sequence | Choose a filter sequence or switch sequencing off. |
| K2 · Inc Clock | Choose a clock division for stepping forward. |
| K3 · Reset Clock | Choose a clock division for returning to the first step. |

**Triggers**

| Control | What it does |
| --- | --- |
| How to use it | Select Inc, Dec or Reset and push to move forward, move back or return to the first step manually. |
| K1 · Sequence | Choose a filter sequence or switch sequencing off. |
| K2 · Inc Clock | Choose a clock division for stepping forward. |
| K3 · Dec Clock | Choose a clock division for stepping backward. |
| K1 · Reset Clock | Choose a clock division for returning to the first step. |
| K2 · Env Trigger | Choose how the input envelope advances or resets the sequence. |
| K3 · Trig Level | Set the input level that triggers a sequencer action. |

</details>

<a id="controls-02"></a>

## Knobs through Output

[![Cortex Filter control assignments for Knobs, LFO, Envelope follower, Output](controls-02.webp)](controls-02.webp)

<details>
<summary>Read the image labels as text</summary>

**Knobs**

| Control | What it does |
| --- | --- |
| How to use it | Use Minus or Plus to change groups. Turn the wheel to select a row and push to edit or execute its action. |
| K1 · Morph | Move along the cube’s morph axis between filter responses. |
| K2 · Freq | Move along the frequency axis of the current cube. |
| K3 · Transform | Move along the third axis to reshape the filter response. |
| K2 · Emphasis | Change the strength of the filter’s peaks and valleys. |
| K3 · Glide | Smooth movements of the point through the cube. |

**LFO**

| Control | What it does |
| --- | --- |
| How to use it | Use Minus or Plus to change groups. Turn the wheel to select a row and push to edit or execute its action. |
| K1 · LFO Sync | Choose the clock or division that sets the modulation period. |
| K2 · LFO Rate | Set how fast the LFO cycles. |
| K3 · LFO Shape | Choose the waveform that drives modulation. |
| K1 · LFO Phase | Offset the LFO phases across the three axes to turn a sweep into an orbit. |
| K2 · LFO > Morph | Set the strength and direction of LFO modulation on morph. |
| K3 · LFO > Freq | Set the strength and direction of LFO modulation on freq. |
| K3 · LFO > Transform | Set the strength and direction of LFO modulation on transform. |

**Envelope follower**

| Control | What it does |
| --- | --- |
| How to use it | Use Minus or Plus to change groups. Turn the wheel to select a row and push to edit or execute its action. |
| K1 · Env Gain | Set the input sensitivity of the envelope follower. |
| K2 · Env Attack | Set how fast the follower responds to a louder input. |
| K3 · Env Release | Set how fast the follower falls after the input gets quieter. |
| K1 · Env > Morph | Set the strength and direction of Env modulation on morph. |
| K2 · Env > Freq | Set the strength and direction of Env modulation on freq. |
| K3 · Env > Transform | Set the strength and direction of Env modulation on transform. |
| K3 · Env Source | Choose what the envelope follows: the input or the sidechain. |

**Output**

| Control | What it does |
| --- | --- |
| How to use it | Use Minus or Plus to change groups. Turn the wheel to select a row and push to edit or execute its action. |
| K1 · Drive | Push the signal into saturation. |
| K2 · Mix | Balance the processed signal with the dry input. |
| K3 · Output | Set the final stereo output level. |
| K3 · Spread | Separate the left and right positions in morph space. |

</details>

[Back to the project README](../../../README.md)
