# Grid

Grid is a four-channel clock and CV firmware for the µO_C, a Teensy 3.2 Ornament & Crime module with a DAC8565. It boots straight into Grid and reuses the module's calibration support. Each of the four outputs runs an independent lane of waveform, pattern and patch settings, all driven by one shared transport. The firmware is part of the Phazerville fork of Ornament & Crime. Grid is inspired by ALM Busy Circuits' [Pamela's PRO Workout](https://busycircuits.com/pages/alm034) and is not affiliated with ALM.

<p align="center">
  <img src="docs/grid-ui.png" alt="Grid on the µO_C panel" width="280">
</p>

## Flash the ready-made HEX

This is for the µO_C with a Teensy 3.2 and DAC8565. It does not apply to Teensy 4.x.

Grid and Phazerville settings share the same app-settings area on real hardware. Saving in Grid replaces Phazerville's global settings, including user scales and output auto-tune data. Back up Phazerville before you save Grid settings on the same board.

1. Download `Grid-vX.Y.Z.hex` from [Releases](https://github.com/YYUUGGOO/Grid/releases/latest).
2. Install [Teensy Loader](https://www.pjrc.com/teensy/loader.html).
3. Power the module from your Eurorack supply and connect the Teensy with a micro-USB data cable. A charge-only cable won't work. This assumes the Teensy's USB power trace is cut, as in the O_C build guide. If it isn't, don't connect USB and rack power at the same time. If you want to check, connect the module via USB only first. If it stays off you can connect to rack power and connect via USB again.
4. In Teensy Loader, choose **File > Open HEX File** and select the Grid HEX.
5. Press the program button on the Teensy, on the back of the module. If the module already runs Grid or Phazerville 1.8.1 or later, you can use **Reflash** in the **Setup / About** app instead: turn the left encoder until it shows, then press it.
6. Click **Program**, then **Reboot**. With **Auto** turned on, the loader does both as soon as you press the button.

A progress bar appears briefly while the firmware uploads. After the reboot, the display shows the boot menu for about two seconds and then Grid.

Updating a calibrated module keeps its calibration. A newly built module must be calibrated first: hold the left encoder while the boot menu shows `[L] => Calibrate`.

## Build from source

On macOS or Linux, install Python 3.9 or later and GNU Make. The first setup downloads PlatformIO and the Teensy toolchain.

```sh
make setup     # creates .venv and installs PlatformIO and pyelftools
make test      # builds tests/grid_engine.cpp and runs the timing and modulation tests
make firmware  # builds the Grid HEX and runs the image audit
make upload    # flashes the Teensy over USB with the teensy-gui protocol
```

The HEX is written to `.pio/build/grid/`. The build also writes an audit report to `.build/firmware-health.json`. Use `make firmware` before `make upload`, which runs the same audit before it flashes.

GitHub Actions builds the HEX on every push to `main`. Pushing a `v*` tag that matches `VERSION` in `src/OC_strings.cpp` also publishes it as a release.

### Panel and signal flow

| Control | Function |
| --- | --- |
| TR1 / TR2 | External clock / phase reset |
| TR3 / TR4 | Run gate / trigger one-shot lanes and cross sample-and-hold |
| CV1–4 | Per-parameter modulation or a sampled CV source |
| Out A–D | Independent 0–5 V lanes driven by the same transport |
| Up / Down | Toggle transport / reset phase |
| Left encoder | Select lane on the overview or navigate fields in an editor. Press for Clock or overview. |
| Right encoder | Change rate on the overview or edit the selected field. Press to cycle Wave, Pattern, Patch, and Scope. |
| Hold Left encoder | Open Scope from any page. Press Left to return to the overview. |
| Hold Up | Open Presets. Press Left to return to the overview. |
| Hold Down | Request a settings save. Stop the transport and release TR3 to let it write. |

- **Clock** sets 10–300 BPM (hold the left encoder while turning the right for 0.01 BPM steps), ±500 ppm internal oscillator trim, internal, external or USB MIDI source, and external resolution at 1, 2, 4, 8, 12, or 24 PPQN. The edit screen also shows maximum ISR time, maximum slot interval, and overruns on hardware.
- **Wave** sets rates from /16384 to ×192 including fractional rates, pulse and smooth pulse, triangle, sine, ramps, exponential and logarithmic curves, envelopes, trapezoid, stepped/gliding random, ratchets, and sampled CV. Each lane has controls for width, phase, level, offset, slew, inversion, mute, and one-shot operation.
- **Pattern** has probability, Euclidean hits, rotation, padding, random fill, repeatable random loops, loop rests and shift, and timing effects. Swing moves the offbeat within a pair while landing the next pair on the grid. The other timing effects vary the rate over the pattern.
- **Patch** has scale and root for pitch quantization, cross-output/CV operations, and independent CV depth and bias for each assignable parameter. Cross operations read each lane's raw waveform before cross processing, which gives mutual routes a defined result. Pattern CV is read at the lane's next cycle.
- **Scope** draws the outputs on the module. The left encoder selects all four or a single lane with a 0–5 V scale, and the right encoder sets the window from 25 ms to 5 min. Windows up to 500 ms trigger on a rising edge of the shown lane, or of the lane selected on the overview when all four are shown. They redraw after 1 s without an edge. Longer windows scroll. Every DAC slot is captured, so narrow pulses stay visible. The traces show the values sent to the DAC, not a measurement at the jacks.

Grid covers the main clocked modulation categories found in Pamela's PRO Workout. It has eight preset slots and uses the µO_C's four outputs and native panel. [ALM feature reference](https://busycircuits.com/pages/alm034)

### Presets

Hold Up to open the eight preset slots. A preset stores the whole setup, including tempo and clock source, but keeps the module's own clock trim when you load it.

- The left encoder picks a slot. The right encoder picks Load, Save, Rename or Clear, and pressing it runs the action. Saving over a preset and Clear ask "Sure?" first; press again to go ahead.
- To rename, move with the left encoder, change the character with the right, and press right to keep the name or left to cancel.
- Presets load while the clock is running. New, renamed and cleared presets are written to the module once the transport is stopped and TR3 is low. Until then the page shows "Stop/save", and turning the module off loses the change. Writing also stores the current setup, which Grid starts with next time.
- The percentage shows how much of the preset memory is used. Eight typical setups fit. Very complex ones take more room, so as few as three fit if every setting is changed.

Settings saved with v0.1.0 are kept. Going back to v0.1.0 starts it with default settings.

### USB MIDI clock

Connect the module's Teensy to a computer over USB and set **Source** on the Clock page to **MIDI**. Then send MIDI clock and transport to it from your DAW.

- Grid follows Start, Stop, Continue and song position. If a song resumes mid-beat, Grid comes in on the next quarter note.
- Devices that send clock without Start also work: press Up to run.
- MIDI clock is always 24 PPQN. The header shows MIDI while waiting and LOCK when it follows the clock.
- USB delivers clocks unevenly, about 1 ms apart. Grid evens this out, so it takes a few beats to settle after a tempo change. If the clock stops without a Stop message, the outputs stop after half a second.

The USB power note in the flashing steps applies here too.

### Timing and hardware verification

Grid uses timestamped clock input and a 56-bit phase accumulator. Its PIT schedules 25 µs DAC slots. It stages the next output values, issues a simultaneous DAC update at the start of the next slot, and sends a short OLED chunk when the slot has enough time left. A busy patch gets one chunk every 32 slots regardless, which can delay the following DAC update by part of a chunk. On external clock, period filtering and bounded phase correction keep the phase moving forward. Loss of clock stops the outputs. [DAC8565 simultaneous update](https://www.ti.com/lit/ds/symlink/dac8565.pdf)

`make test` checks phase across cycle-counter rollover, internal division and multiplication, external and MIDI lock and dropout, ppm trim, and swung downbeats. It also checks preset storage. The DAC pipeline adds one slot between rendering and output on hardware. Before relying on it as the rack master, measure OUT A–D on a scope with the display active and all four lanes changing. Compare a long series of straight clock intervals to a known reference, measure A-to-D edge skew and peak-to-peak jitter, and check the Clock page for overruns. The host tests describe the scheduler only. Physical oscillator accuracy, SPI completion time, and analog edge timing require the module.

## Layout

- `src/` is the firmware source used by the Grid build. `src/grid/` holds the clock and modulation engine.
- `tests/` holds the host tests for the engine and preset storage.
- `scripts/` holds the PlatformIO hooks that name the image and audit it before upload.
- `platformio.ini` defines the single `grid` environment.

## Credits

Many minds before this one made the project possible. Attribution is present in the git commit log and within individual files.

This fork is the Phazerville Suite for Ornament & Crime, maintained at [djphazer/O_C-Phazerville](https://github.com/djphazer/O_C-Phazerville). It is a fork of [Benisphere Suite](https://github.com/benirose/O_C-BenisphereSuite), which is a fork of [Hemisphere Suite](https://github.com/Chysn/O_C-HemisphereSuite) by Jason Justian (Chysn) RIP. Thanks to Paul Stoffregen (PJRC) for Teensy driver code and support, and to the other contributors credited in the upstream repository.

ornament**s** & crime**s** was a collaborative firmware project by Patrick Dowling (pld), mxmxmx, and Tim Churches (bennelong.bicyclist), extending the original firmware for the o_C / ASR eurorack module, designed by mxmxmx. See [ornament-and-cri.me](http://ornament-and-cri.me/).

## License

Except where otherwise noted in file headers, all code herein is generally considered MIT licensed. However, there are some GPLv3 bits included, so the whole thing is also subject to compliance with the GPL. [More info here](https://ornament-and-cri.me/licensing/).
