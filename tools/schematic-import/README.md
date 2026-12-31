# Schematic image or PDF to Céline sheet

Takes a pedal or amplifier schematic as an image or a PDF and produces a `.celsch` that opens in
Céline, plus evidence of whether it was read correctly.

    image or PDF --(Claude reads it, twice)--> circuit.json --(celine_import.py)--> .celsch, .png, .bench.json

Claude does the reading. Everything after that is a script, so the same `circuit.json`
always gives the same sheet, and a mistake is corrected in `circuit.json`, not in the drawing.

## Running it

Ask Claude Code, in this repository:

> Follow tools/schematic-import/README.md for ~/Downloads/my-pedal.pdf

Or by hand, once there is a `circuit.json`:

    python3 tools/schematic-import/celine_import.py run my-pedal.json

`run` checks the circuit, draws it, runs it on Céline's own engine and sets the Output knob
to a safe level. The first run builds the bench in `Builds/bench` (several minutes; needs
CMake and a C++23 compiler, as Céline does). `check` and `draw` need only Python 3.9+. `view` downloads its
PDF reader (pypdfium2 and Pillow) into `Builds/` the first time, leaving your own Python alone.

To hear it without opening Céline: `celine_import.py bench my-pedal.celsch --wav di.wav out.wav --set Drive=0.8`

**Turn your monitors down before opening a new sheet.**

## Reading the image (instructions for Claude)

Work in a folder outside `source/`, and keep the image beside the `circuit.json`. Never commit.

1. **Look closely.** Run `celine_import.py view` on the file, image or PDF. It writes a whole-page
   picture and overlapping close-ups to a `-pages` folder beside it. For a PDF of several pages it
   first gives only the whole pages: find the schematic, then add `--page 3` (or `2-4`). Read
   every close-up. If a value is still not legible, say so and ask for a better scan.
2. **Decide what is being modelled**, and record it under `"assumptions"`:
   - One Input, one Output, one signal path. For a multi-channel amp, ask which channel.
   - Replace the power supply with `"supplies"` at the voltages printed on the drawing.
     Céline has no mains, and a rectifier costs CPU. Keep dropping resistors and filter
     capacitors between B+ nodes if sag matters; then only the first node is a supply.
   - A speaker is an 8 Ω resistor (or the tap's impedance). There is no speaker part.
   - Leave out bypass switching, status LEDs, heaters and jack switching.
   - Céline cannot model optocouplers, OTAs, BBD delays, digital chips or spring tanks. If
     the circuit depends on one, stop and say so before going on.
3. **First reading, part by part.** Fill in `"parts"`: every ref, value, model and pin, with
   `"at"` as the symbol's centre in image pixels, which is what makes the sheet resemble the
   original. Measure in the whole-page picture; `view` prints which part of it each close-up
   shows. For a schematic over several pages, give each part its `"page"` too. A dot is a join; two wires crossing without a dot are not joined, unless the
   drawing plainly never uses dots. Follow labelled nets and off-page arrows by name.
4. **Second reading, net by net.** Go back to the image, not to the first reading. Follow each
   wire end to end and list every pin on it in `"second_reading"."nets"`; list every value
   again in `"values"`. The script compares the two, and each disagreement sends you back to
   the image. Copying the first reading makes this step worthless.
   If `view` found text in the PDF, also name its file in `"text_layer"`. The script then reports
   any value or model the PDF does not print, and any part ref in it that was missed. It is a
   check, not a reading: it cannot see wires.
5. **Mark doubt.** Give a part `"uncertain": "why"` rather than guessing silently.
6. **Run `run`** and fix everything it calls an ERROR. For each WARNING, look at the image
   again and either fix it or explain it. Put voltages printed on the drawing in
   `"voltages"`: agreement there is the best evidence that the reading is right.
7. **Look at the `.png`** beside the original and compare them stage by stage.
8. **Report** the sheet's path, the assumptions, substitutions and uncertain parts, any
   voltage that disagrees, and what each knob does.

## circuit.json

```json
{
  "name": "What it is",
  "source": "the image",
  "assumptions": ["..."],
  "supplies": {"+9V": 9, "VREF": 4.5},
  "parts": [
    {"ref": "R1", "type": "resistor", "value": "4k7", "at": [310, 200], "pins": {"1": "in", "2": "base"}},
    {"ref": "Q1", "type": "bjt", "model": "BC549C", "at": [380, 200], "pins": {"b": "base", "c": "col", "e": "gnd"}}
  ],
  "voltages": {"col": "4.5V"},
  "open_pins": ["SW1.b"],
  "second_reading": {
    "values": {"R1": "4k7", "Q1": "BC549C"},
    "nets": [["IN", "R1"], ["R1", "Q1.b"]]
  }
}
```

For a PDF with text, add these. `area` (left, top, right, bottom) keeps other figures on the page
out of it, and `left_out` lists refs that are absent on purpose:

```json
  "text_layer": {"file": "my-pedal-pages/page-3-text.json", "area": [0, 0, 1600, 900]},
  "left_out": ["D9", "R40"]
```

`gnd` is ground. Any other net name is free. `examples/` has complete files.

`celine_import.py parts` lists every type, its pins and Céline's models. Beyond the pins:

| Type | Fields |
|---|---|
| resistor, inductor | `value` |
| capacitor | `value` with its unit; from 1 µF up also `polarised`, whose pins are then `+` and `-` |
| pot | `value`, `taper` (`A`, `B`, `C`, `5A` to `30A`), `position` 0 to 1, `label` for the knob's name |
| switch | `closed`, `label` |
| spdt, sp3t | `throw` it starts on (`a`, `b`, `c`, `off`), `centre_off` for an ON-OFF-ON |
| 6way | `throw` it starts on, `1` to `6`; its pins are `com` and `1` to `6`. A rotary selector with fewer ways leaves the spare throws in `open_pins` |
| diode, bjt, jfet, mosfet, triode, pentode, rectifier | `model`, as printed |
| opamp | `model`, `v+`, `v-` (0 for ground). One part per amplifier, not per package |
| lm386 | `supply` |
| transformer | `primary_turns`, `secondary_turns`; `model` is `Real` unless given |
| transformer_ct | the same. **The tapped (plate) winding is the secondary**, and the speaker goes on the primary |
| vsource, isource, lfo | `value`; the LFO also takes `hz` |

- **Pots:** `cw` is the lug the wiper reaches at full clockwise. For a volume control that is the
  signal end and `ccw` is ground. Wired as a variable resistor, use `ccw` and `w` if turning up
  adds resistance, `cw` and `w` if it removes it, and tie the spare lug to `w`. The bench sweeps
  every knob, so a backwards one shows.
- **Ganging:** parts with the same `label` move together. Two unrelated pots must not both be
  called "Volume". A double-pole switch is two switches with one label.
- **Models Céline lacks:** the script stops and lists what there is. Name the stand-in with
  `"use"`; it is reported as a substitution, never made silently.

## What is checked

- Two readings agree on every value and every net.
- Values, models and refs agree with the PDF's own text, where it has any. Scans have none.
- Values are standard ones with sensible prefixes, and `.022` with no unit is refused.
- No net has a single pin, no part is shorted, and every node has a DC path.
- The drawing holds exactly the nets asked for: worked out from the written file, then again
  by Céline's own `extractNets()`.
- Céline builds it, finds a bias point and holds no samples.
- Bias voltages match those printed, signal reaches the output, and each control does something.

None of this proves the drawing itself was right, or that it sounds like the original.
Céline's own limits are in `modules/CelineEngine/LIMITATIONS.md`.

## Files

- `celine_import.py`: reads Céline's part list from `source/Schematic/Element.h`, so new models
  appear without a change here.
- `pages.py`: what `view` runs.
- `bench/`: `celine-bench`, the plugin's own code run without a window. It joins Céline's build
  through `CMAKE_PROJECT_Celine_INCLUDE`, so `CMakeLists.txt` is untouched.
- `test_celine_import.py`: the script's tests. No build needed.
