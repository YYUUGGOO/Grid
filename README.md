# Grid

Grid is a four-channel clock and CV firmware for the µO_C, a Teensy 3.2 Ornament & Crime module with a DAC8565. It boots straight into Grid and reuses the module's calibration support. Each of the four outputs runs an independent lane of waveform, pattern and patch settings, all driven by one shared transport. The firmware is part of the Phazerville fork of Ornament & Crime.

<img src="docs/grid-ui.png" alt="Grid on the µO_C panel" width="280">

## Build, test and flash

On macOS or Linux, install Python 3.9 or later and GNU Make. The first setup downloads PlatformIO and the Teensy toolchain.

```sh
make setup     # creates .venv and installs PlatformIO and pyelftools
make test      # builds tests/grid_engine.cpp and runs the timing and modulation tests
make firmware  # builds the Grid HEX and runs the image audit
make upload    # flashes the Teensy over USB with the teensy-gui protocol
```

The HEX is written to `.pio/build/grid/`. The build also writes an audit report to `.build/firmware-health.json`. Use `make firmware` before `make upload`, which runs the same audit before it flashes.

Saved Grid and Phazerville settings share the same app-settings area on real hardware. Saving in Grid also replaces the global settings, including user scales and output auto-tune data. Back up Phazerville before saving Grid settings on the same board.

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
| Hold Down | Request a settings save. Stop the transport and release TR3 to let it write. |

- **Clock** sets 10–300 BPM (hold the left encoder while turning the right for 0.01 BPM steps), ±500 ppm internal oscillator trim, internal/external source, and external resolution at 1, 2, 4, 8, 12, or 24 PPQN. The edit screen also shows maximum ISR time, maximum slot interval, and overruns on hardware.
- **Wave** sets rates from /16384 to ×192 including fractional rates, pulse and smooth pulse, triangle, sine, ramps, exponential and logarithmic curves, envelopes, trapezoid, stepped/gliding random, ratchets, and sampled CV. Each lane has controls for width, phase, level, offset, slew, inversion, mute, and one-shot operation.
- **Pattern** has probability, Euclidean hits, rotation, padding, random fill, repeatable random loops, loop rests and shift, and timing effects. Swing moves the offbeat within a pair while landing the next pair on the grid. The other timing effects vary the rate over the pattern.
- **Patch** has scale and root for pitch quantization, cross-output/CV operations, and independent CV depth and bias for each assignable parameter. Cross operations read each lane's raw waveform before cross processing, which gives mutual routes a defined result. Pattern CV is read at the lane's next cycle.
- **Scope** draws the outputs on the module. The left encoder selects all four or a single lane with a 0–5 V scale, and the right encoder sets the window from 25 ms to 5 min. Windows up to 500 ms trigger on a rising edge of the shown lane, or of the lane selected on the overview when all four are shown. They redraw after 1 s without an edge. Longer windows scroll. Every DAC slot is captured, so narrow pulses stay visible. The traces show the values sent to the DAC, not a measurement at the jacks.

Grid covers the main clocked modulation categories from Pamela's PRO Workout. It saves one configuration and uses the µO_C's four outputs and native panel. [ALM feature reference](https://busycircuits.com/pages/alm034)

### Timing and hardware verification

Grid uses timestamped clock input and a 56-bit phase accumulator. Its PIT schedules 25 µs DAC slots. It stages the next output values, issues a simultaneous DAC update at the start of the next slot, and sends a short OLED chunk when the slot has enough time left. A busy patch gets one chunk every 32 slots regardless, which can delay the following DAC update by part of a chunk. On external clock, period filtering and bounded phase correction keep the phase moving forward. Loss of clock stops the outputs. [DAC8565 simultaneous update](https://www.ti.com/lit/ds/symlink/dac8565.pdf)

`make test` checks phase across cycle-counter rollover, internal division and multiplication, external lock and dropout, ppm trim, and swung downbeats. The DAC pipeline adds one slot between rendering and output on hardware. Before relying on it as the rack master, measure OUT A–D on a scope with the display active and all four lanes changing. Compare a long series of straight clock intervals to a known reference, measure A-to-D edge skew and peak-to-peak jitter, and check the Clock page for overruns. The host tests describe the scheduler only. Physical oscillator accuracy, SPI completion time, and analog edge timing require the module.

## Layout

- `src/` is the firmware source used by the Grid build. `src/grid/` holds the clock and modulation engine.
- `tests/grid_engine.cpp` is the host test for the engine.
- `scripts/` holds the PlatformIO hooks that name the image and audit it before upload.
- `platformio.ini` defines the single `grid` environment.

## Credits

Many minds before this one made the project possible. Attribution is present in the git commit log and within individual files.

This fork is the Phazerville Suite for Ornament & Crime, maintained at [djphazer/O_C-Phazerville](https://github.com/djphazer/O_C-Phazerville). It is a fork of [Benisphere Suite](https://github.com/benirose/O_C-BenisphereSuite), which is a fork of [Hemisphere Suite](https://github.com/Chysn/O_C-HemisphereSuite) by Jason Justian (Chysn) RIP. Thanks to Paul Stoffregen (PJRC) for Teensy driver code and support, and to the other contributors credited in the upstream repository.

ornament**s** & crime**s** was a collaborative firmware project by Patrick Dowling (pld), mxmxmx, and Tim Churches (bennelong.bicyclist), extending the original firmware for the o_C / ASR eurorack module, designed by mxmxmx. See [ornament-and-cri.me](http://ornament-and-cri.me/).

## License

Except where otherwise noted in file headers, all code herein is generally considered MIT licensed. However, there are some GPLv3 bits included, so the whole thing is also subject to compliance with the GPL. [More info here](https://ornament-and-cri.me/licensing/).
