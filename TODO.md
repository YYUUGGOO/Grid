# To do

## Planned

- [ ] Try USB MIDI clock and presets on a real module, and check "ISR max us" and "Overruns" on the Clock page while MIDI is locked.

## Done

- [x] USB MIDI clock sync, with Start, Stop, Continue and song position.
- [x] Eight named preset slots.

## Ideas

Not decided yet.

### Playing live

- [ ] Tap tempo.
- [ ] Load a preset on the next bar, so changes land in time.
- [ ] Mute and unmute lanes from the overview, landing on the beat.
- [ ] Choose what TR3 and TR4 do: run, fill, mute, next preset or new random seed.
- [ ] Keep playing at the last tempo when the external clock drops out, as an option.

### Editing

- [ ] Copy and paste a lane, or reset it to its defaults.
- [ ] Randomize a lane, with one step of undo.
- [ ] Draw the waveform and Euclidean pattern while editing them.

### Sound and patterns

- [ ] More scales, and a scale you can edit note by note.
- [ ] A step sequencer shape with a value for each step.
- [ ] Reset a lane every N bars, to keep odd rates and patterns in phase.
- [ ] Trigger lengths in milliseconds as well as percent, for drum modules.

### MIDI and computer

- [ ] Send MIDI clock, so Grid can be the master for a DAW.
- [ ] Back up and restore presets over USB with SysEx.
- [ ] Control lane settings with MIDI CC.

### Testing

- [ ] Measure jitter and edge timing on real hardware with a scope, and publish the results.
