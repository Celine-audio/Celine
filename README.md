<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/icons/logo.svg">
    <img alt="Céline" src="docs/readme/logo-light.svg" width="200">
  </picture>
  <br><br>
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/designer.svg">
    <img alt="designer" src="docs/readme/designer-light.svg" width="300">
  </picture>
</p>

<p align="center">
  <b>Real-time SPICE circuit simulator.</b><br>
  Your schematic, solved every sample, live.
</p>

<p align="center">
  <a href="https://github.com/Celine-audio/Celine/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/Celine-audio/Celine?color=7647c0&label=release"></a>
  <img alt="VST3, AU, CLAP, LV2, Standalone" src="https://img.shields.io/badge/VST3%20·%20AU%20·%20CLAP%20·%20LV2%20·%20Standalone-37364a">
  <img alt="macOS, Windows, Linux" src="https://img.shields.io/badge/macOS%20·%20Windows%20·%20Linux-37364a">
  <a href="COPYING"><img alt="AGPLv3" src="https://img.shields.io/badge/licence-AGPLv3-37364a"></a>
</p>

<p align="center">
  <a href="https://github.com/Celine-audio/Celine/releases/latest"><b>Download</b></a> ·
  <a href="https://celine-audio.github.io/CelineWebsite/">Website</a> ·
  <a href="https://github.com/Celine-audio/CelineEngine/blob/main/LIMITATIONS.md">Known limitations</a>
</p>

<p align="center">
  <img alt="Céline's editor with a diode clipper on the sheet: the parts palette and zoom card on the left, the circuit in the centre (input through a 10k resistor into two antiparallel 1N4148 diodes to ground, then a 100k Volume pot to the output), the shortcuts card on the right, and Input, Volume, Output and Channels along the bottom." src="docs/screenshots/interface.png" width="900">
</p>

> [!WARNING]
> **Turn your monitors down first.** A wrong component value can produce very loud audio levels.

## How it works

<table>
  <tr>
    <td align="center" width="33%">
      <img src="docs/readme/draw.svg" width="40" alt=""><br>
      <b>1 · Draw</b><br>
      <sub>Place parts on the grid and wire them on the sheet.</sub>
    </td>
    <td align="center" width="33%">
      <img src="docs/readme/rebuild.svg" width="40" alt=""><br>
      <b>2 · Rebuild</b><br>
      <sub>The engine compiles the circuit equations and solves them every sample.</sub>
    </td>
    <td align="center" width="33%">
      <img src="docs/readme/play.svg" width="40" alt=""><br>
      <b>3 · Play</b><br>
      <sub>Every potentiometer and switch appears along the bottom band, ready to use live.</sub>
    </td>
  </tr>
</table>

## Parts

<table>
  <tr>
    <td align="center"><img src="docs/readme/parts/resistor.svg" width="56" alt=""><br><sub>Resistor</sub></td>
    <td align="center"><img src="docs/readme/parts/capacitor.svg" width="56" alt=""><br><sub>Capacitor</sub></td>
    <td align="center"><img src="docs/readme/parts/inductor.svg" width="56" alt=""><br><sub>Inductor</sub></td>
    <td align="center"><img src="docs/readme/parts/transformer.svg" width="56" alt=""><br><sub>Transformer</sub></td>
    <td align="center"><img src="docs/readme/parts/potentiometer.svg" width="56" alt=""><br><sub>Potentiometer</sub></td>
    <td align="center"><img src="docs/readme/parts/diode.svg" width="56" alt=""><br><sub>Diode</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/readme/parts/transistor-npn.svg" width="56" alt=""><br><sub>BJT</sub></td>
    <td align="center"><img src="docs/readme/parts/jfet-n.svg" width="56" alt=""><br><sub>JFET</sub></td>
    <td align="center"><img src="docs/readme/parts/mosfet-n.svg" width="56" alt=""><br><sub>MOSFET</sub></td>
    <td align="center"><img src="docs/readme/parts/opamp.svg" width="56" alt=""><br><sub>Op-amp</sub></td>
    <td align="center"><img src="docs/readme/parts/triode.svg" width="56" alt=""><br><sub>Triode</sub></td>
    <td align="center"><img src="docs/readme/parts/pentode.svg" width="56" alt=""><br><sub>Pentode</sub></td>
  </tr>
</table>

Also included: vacuum rectifier diodes, LM386 power amp, speaker loads, switches (SPST, SPDT, SP3T), centre-tapped transformers, scopes, probes, named nodes, voltage sources, group boxes, and text notes.

Every non-linear part is fitted to its maker's datasheet. Valves follow the equations of
[Norman Koren](https://www.normankoren.com/Audio/index.html) and
[Dempwolf & Zölzer](https://dafx.de/paper-archive/2011/Papers/76_e.pdf).

<table>
  <tr><td width="48" align="center"><img src="docs/readme/linked.svg" width="24" height="24" alt=""></td><td><b>Linked controls</b></td><td>Give pots or switches the same name and they share one control.</td></tr>
  <tr><td width="48" align="center"><img src="docs/readme/probes.svg" width="24" height="24" alt=""></td><td><b>Scopes &amp; probes</b></td><td>Watch up to 12 nodes or differential pairs in a live trace window with AC coupling, trigger, and cursor readout.</td></tr>
  <tr><td width="48" align="center"><img src="docs/readme/file.svg" width="24" height="24" alt=""></td><td><b>File playback</b></td><td>Feed the input from an audio file to test circuits without live input.</td></tr>
  <tr><td width="48" align="center"><img src="docs/readme/oversampling.svg" width="24" height="24" alt=""></td><td><b>Oversampling</b></td><td>2× to 16× oversampling to reduce aliasing on non-linear stages.</td></tr>
  <tr><td width="48" align="center"><img src="docs/readme/levels.svg" width="24" height="24" alt=""></td><td><b>Calibrated levels</b></td><td>Read Input and Output in dBu from the simulated voltage readings.</td></tr>
  <tr><td width="48" align="center"><img src="docs/readme/presets.svg" width="24" height="24" alt=""></td><td><b>Presets</b></td><td><code>.celsch</code> files store the schematic and knob positions in a searchable library, with Quick Look previews on macOS.</td></tr>
  <tr><td width="48" align="center"><img src="docs/readme/kicad.svg" width="24" height="24" alt=""></td><td><b>KiCad export</b></td><td>Export pedal schematics as a KiCad 9 project (<code>.kicad_pro</code> and <code>.kicad_sch</code>) with footprints.</td></tr>
</table>

## Shortcuts

| Keys | Does |
|---|---|
| <kbd>S</kbd> <kbd>X</kbd> <kbd>F</kbd> | Select, delete, fit to screen |
| <kbd>W</kbd> <kbd>G</kbd> <kbd>I</kbd> <kbd>O</kbd> | Wire, ground, input, output |
| <kbd>R</kbd> <kbd>C</kbd> <kbd>L</kbd> <kbd>D</kbd> <kbd>T</kbd> <kbd>B</kbd> | Resistor, capacitor, inductor, diode, transistor, box |
| <kbd>Cmd</kbd>/<kbd>Ctrl</kbd> + <kbd>R</kbd> · <kbd>F</kbd> | Rotate · flip |
| Right-drag · middle-drag · two-finger drag | Pan canvas |
| Wheel · pinch · <kbd>Shift</kbd> + two-finger drag | Zoom |
| Right-click · middle-click on part | Rotate, flip, copy, or delete · clone part |

## Install

| | Formats |
|---|---|
| **macOS** 11+ | VST3 · AU · CLAP · LV2 · Standalone |
| **Windows** | VST3 · CLAP · LV2 · Standalone (ASIO, WASAPI, DirectSound) |
| **Linux** | VST3 · CLAP · LV2 · Standalone |

On macOS, open the `.dmg` and drag each format onto the corresponding folder. On Windows, run the
`-Setup.exe` installer. The `.zip` files contain the individual files for installing by hand.

> [!NOTE]
> The builds are not code-signed, so Gatekeeper and SmartScreen will warn on first run.
> On macOS, clear each file you install with:
> ```bash
> xattr -d com.apple.quarantine <file_path>
> ```

<p>
  <img alt="ASIO Compatible. ASIO is a registered trademark of Steinberg Media Technologies GmbH"
       src="docs/logos/ASIO.png" height="78">
  &nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/logos/VST.png">
    <img alt="VST Compatible. VST is a registered trademark of Steinberg Media Technologies GmbH" src="docs/logos/VST_2.png" height="78">
  </picture>
  &nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/logos/AU-onwhite.svg">
    <img alt="Audio Units" src="docs/logos/AU.svg" height="78">
  </picture>
  &nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/logos/CLAP-white.png">
    <img alt="CLAP" src="docs/logos/CLAP.svg" height="70">
  </picture>
  &nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/logos/lv2_white.svg">
    <img alt="LV2" src="docs/logos/lv2_black.svg" height="52">
  </picture>
</p>

## Build

Needs **CMake 3.25+** and a **C++23** compiler. The submodules are required (JUCE, the
engine, the shared interface, the shared CMake modules and the CLAP wrapper):

```bash
git clone --recursive https://github.com/Celine-audio/Celine.git
cmake -B Builds -DCMAKE_BUILD_TYPE=Release
cmake --build Builds
ctest --test-dir Builds --output-on-failure
```

If you cloned without `--recursive`, run `git submodule update --init --recursive`.
Add `-G Ninja` if available. On macOS, `-DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"` builds a
universal binary.

Built on [JUCE](https://juce.com) 9, with the build system derived from
[Pamplejuce](https://github.com/sudara/pamplejuce) and CLAP from
[clap-juce-extensions](https://github.com/free-audio/clap-juce-extensions).

## Licence

<img alt="Licensed under the GNU AGPL v3" src="docs/logos/AGPLv3.svg" height="48" align="right">

Céline is free software under the [GNU AGPL v3](COPYING), inherited from JUCE's free licence.
The full notices are in [`LICENSE`](LICENSE) and [`THIRD-PARTY-NOTICES`](THIRD-PARTY-NOTICES),
and in the plugin under **Settings → About**.

Using it costs nothing and obliges nothing. The audio you record and the circuits you draw
are yours. You may fork and modify it, provided you do so under the AGPLv3.

Provided as-is, without warranty of any kind. Céline aims to emulate analogue circuits
faithfully but makes no guarantee about the accuracy of its simulations.

**AI disclosure.** Céline contains no AI. AI assistants were used alongside the authors
during development. Céline remains the authors' work.

<details>
<summary><b>Credits</b></summary>

- Icons from [Font Awesome Free](https://fontawesome.com), under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)
- KiCad export footprints and symbols from [KiCad libraries](https://gitlab.com/kicad/libraries/kicad-symbols), under [CC-BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) with KiCad's design exception
- Typeface [Jura](https://github.com/ossobuffo/jura), by Daniel Johnson with Alexei Vanyashin and Mirko Velimirovic, under the SIL OFL 1.1
- Typeface [JetBrains Mono](https://github.com/JetBrains/JetBrainsMono), © 2020 The JetBrains Mono Project Authors, under the SIL OFL 1.1
- Typeface [Nico Moji](https://fonts.google.com/specimen/Nico+Moji), © 2016 The Nico Moji Project Authors, under the SIL OFL 1.1
- VST® and ASIO® are registered trademarks of Steinberg Media Technologies GmbH
- ASIO Interface Technology by Steinberg Media Technologies GmbH. The
  [ASIO SDK](https://www.steinberg.net/developers/asiosdk-open/) is dual-licensed under
  Steinberg's own licence or the GPLv3. Céline takes the GPL option, which lets an
  ASIO-enabled build stay AGPLv3
- Valve models after [Norman Koren](https://www.normankoren.com/Audio/index.html) and after
  Dempwolf & Zölzer, "[A physically-motivated triode model for circuit simulations](https://dafx.de/paper-archive/2011/Papers/76_e.pdf)" (DAFx-11)

</details>
