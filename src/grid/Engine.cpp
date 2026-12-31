// The whole engine runs inside the 25 us timer slot. The firmware is built for
// size, so this file opts into speed and runs from RAM without flash waits.
#ifdef __arm__
#pragma GCC optimize("O3")
#define GRID_RAM __attribute__((section(".fastrun"), noinline))
#else
#define GRID_RAM
#endif
#include "Engine.h"
#include "Midi.h"
#include <initializer_list>

namespace grid {
namespace {
constexpr uint64_t kCycle = uint64_t{1} << 56;
constexpr uint64_t kPhaseMask = kCycle - 1;
constexpr uint16_t kMinTempo = 1000;
constexpr uint16_t kMaxTempo = 30000;
constexpr uint8_t kNumerators[] = {
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,3,2,5,3,4,5,6,8,12,16,24,32,48,64,96,192
};
constexpr uint16_t kDenominators[] = {
    16384,8192,4096,1024,256,128,64,32,16,12,8,6,5,4,3,2,1,2,1,2,1,1,1,1,1,1,1,1,1,1,1,1,1
};
constexpr uint16_t kScales[] = {0xfff, 0xfff, 0xab5, 0x5ad, 0x295, 0x4a9};
constexpr uint16_t kSine[] = {
  0, 157, 630, 1411, 2494, 3869, 5522, 7438, 9597, 11980, 14563,
  17319, 20228, 23255, 26375, 29556, 32768, 35979, 39160, 42280,
  45307, 48216, 50972, 53555, 55938, 58097, 60013, 61666, 63041,
  64124, 64905, 65378, 65535
};

int clamp(int value, int lo, int hi) {
  return value < lo ? lo : value > hi ? hi : value;
}

uint64_t clock_rate(uint16_t tempo, int trim_ppm) {
  constexpr uint64_t kMinute = uint64_t{kCpuHz} * 6000;
  const uint64_t nominal = (kMinute + tempo / 2) / tempo;
  const uint32_t trim = 1000000 + trim_ppm;
  const uint32_t cycles = (nominal * 1000000 + trim / 2) / trim;
  return (kCycle + cycles / 2) / cycles;
}

uint32_t mix_seed(uint32_t value) {
  value ^= value >> 16;
  value *= 0x7feb352d;
  value ^= value >> 15;
  value *= 0x846ca68b;
  return value ^ (value >> 16);
}

// MIDI always runs at 24 PPQN. Limits are 330 and 9 BPM, a small margin past 10-300.
constexpr uint8_t kMidiPpqn = 24;
constexpr int64_t kMidiMinClock = (int64_t{kCpuHz} * 5 / 2) / 330;
constexpr int64_t kMidiMaxClock = (int64_t{kCpuHz} * 5 / 2) / 9;
// A stalled USB host can hold clocks for a while and then deliver them together,
// so MIDI waits at least this long before it counts a dropout.
constexpr uint32_t kMidiDropout = kCpuHz / 2;

int64_t clamp64(int64_t value, int64_t lo, int64_t hi) {
  return value < lo ? lo : value > hi ? hi : value;
}

int64_t phase_error(uint64_t ideal, uint64_t measured) {
  int64_t error = (ideal - measured) & kPhaseMask;
  if (error > static_cast<int64_t>(kCycle / 2)) error -= static_cast<int64_t>(kCycle);
  return error;
}

uint16_t cv_value(int16_t pitch) {
  return clamp(int32_t{pitch} * kFull / kMaxOutputPitch, 0, kFull);
}

uint16_t multiply(uint16_t a, uint16_t b) {
  return (uint32_t{a} * b + 32768) >> 16;
}

uint16_t sine(uint16_t position) {
  uint16_t phase = position < 32768 ? position : 65535 - position;
  unsigned index = phase >> 10;
  return kSine[index] + ((int32_t{kSine[index + 1] - kSine[index]} * (phase & 1023)) >> 10);
}

uint16_t mod_value(const Lane& lane, const Input& input, Mod param, int base, int upper) {
  const auto& mapping = lane.modulation[param - 1];
  if (!mapping.depth && !mapping.bias) return base;
  // Scale before multiplying so signed bipolar input and the widest parameter
  // range fit in the Cortex-M4's native 32-bit arithmetic.
  const int cv = (input.cv[mapping.cv] * mapping.depth) / kMaxOutputPitch;
  return clamp(base + (cv + mapping.bias) * upper / 100, 0, upper);
}

int16_t quantize(int pitch, uint8_t scale, uint8_t root) {
  if (scale == Free) return pitch;
  const int nearest = (pitch + 64) / 128;
  const uint16_t mask = kScales[scale];
  for (int distance = 0; distance <= 6; ++distance) {
    for (int note : {nearest - distance, nearest + distance}) {
      if (note >= 0 && note <= 60 && (mask & (1u << ((note + 12 - root) % 12))))
        return note * 128;
    }
  }
  return pitch;
}
} // namespace

const uint8_t ppqn_values[] = {1, 2, 4, 8, 12, 24};
const char* const ratio_names[] = {
  "/16384","/8192","/4096","/1024","/256","/128","/64","/32","/16","/12","/8",
  "/6","/5","/4","/3","/2","x1","x1.5","x2","x2.5","x3","x4","x5","x6",
  "x8","x12","x16","x24","x32","x48","x64","x96","x192"
};

Engine::Engine() { apply(settings_); }

void Engine::sanitize(Settings& settings) {
  settings.tempo = clamp(settings.tempo, kMinTempo, kMaxTempo);
  settings.trim_ppm = clamp(settings.trim_ppm, -500, 500);
  settings.ppqn = clamp(settings.ppqn, 0, kPpqnCount - 1);
  settings.external = clamp(settings.external, Internal, Midi);
  for (int i = 0; i < kLaneCount; ++i) {
    Lane& lane = settings.lanes[i];
    lane.ratio = clamp(lane.ratio, 0, kRatioCount - 1);
    lane.shape = clamp(lane.shape, 0, ShapeCount - 1);
    lane.width = clamp(lane.width, 0, 100);
    lane.phase = clamp(lane.phase, 0, 99);
    lane.level = clamp(lane.level, 0, 100);
    lane.offset = clamp(lane.offset, -100, 100);
    lane.slew = clamp(lane.slew, 0, 100);
    lane.chance = clamp(lane.chance, 0, 100);
    lane.steps = clamp(lane.steps, 0, 64);
    lane.ghost = clamp(lane.ghost, 0, 100);
    lane.hits = clamp(lane.hits, 0, 64);
    lane.pad = clamp(lane.pad, 0, 64);
    lane.flex = clamp(lane.flex, 0, FlexCount - 1);
    lane.flex_amount = clamp(lane.flex_amount, 0, 100);
    lane.cross = clamp(lane.cross, 0, CrossCount - 1);
    lane.source = clamp(lane.source, 0, 7);
    lane.scale = clamp(lane.scale, 0, ScaleCount - 1);
    lane.root = clamp(lane.root, 0, 11);
    for (auto& mapping : lane.modulation) {
      mapping.cv = clamp(mapping.cv, 0, 3);
      mapping.depth = clamp(mapping.depth, -100, 100);
      mapping.bias = clamp(mapping.bias, -100, 100);
    }
  }
}

void Engine::apply(const Settings& settings) {
  Settings valid = settings;
  sanitize(valid);
  apply_validated(valid);
}

void Engine::apply_validated(const Settings& settings) {
  // ppqn only sets the clock grid for External. MIDI is fixed at 24 PPQN, and
  // Internal ignores it, so a ppqn change there must not disturb the clock.
  const bool source_changed = settings_.external != settings.external;
  const bool ppqn_changed = settings.external == External && settings_.ppqn != settings.ppqn;
  const bool reconfigure_clock = source_changed || ppqn_changed;
  const bool tempo_changed = settings_.tempo != settings.tempo ||
                             settings_.trim_ppm != settings.trim_ppm;
  if (reconfigure_clock) {
    seen_edge_ = locked_ = false;
    interval_ = 0;
    reset_requested_ = true;
    midi_known_ = midi_armed_ = midi_resume_ = midi_started_ = false;
    midi_position_known_ = false;
    midi_wait_ = 0;
    midi_pulses_ = 1;
  }
  for (int i = 0; i < kLaneCount; ++i) {
    voices_[i].pattern_cycle = UINT32_MAX;
    if (settings_.lanes[i].triggered != settings.lanes[i].triggered)
      voices_[i].complete = settings.lanes[i].triggered;
    if (settings_.lanes[i].ratio != settings.lanes[i].ratio) {
      voices_[i].ratio = settings.lanes[i].ratio;
      set_lane_rate(i);
    }
  }
  settings_ = settings;
  if (!master_rate_ || (tempo_changed && (!settings_.external || !locked_)) || reconfigure_clock)
    set_rate(clock_rate(settings_.tempo, settings_.trim_ppm));
}

void Engine::set_rate(uint64_t rate) {
  master_rate_ = rate;
  for (int i = 0; i < kLaneCount; ++i) set_lane_rate(i);
}

void Engine::set_lane_rate(int lane) {
  auto& v = voices_[lane];
  v.rate = (master_rate_ * kNumerators[v.ratio] + kDenominators[v.ratio] / 2) /
           kDenominators[v.ratio];
}

void Engine::reset_phase(const Input& input) {
  beats_ = 0;
  master_phase_ = 0;
  for (int i = 0; i < kLaneCount; ++i) {
    auto& v = voices_[i];
    v.phase = 0;
    v.cycle = v.render_cycle = 0;
    v.pattern_cycle = UINT32_MAX;
    v.held = v.smoothed = 0;
    v.sampled_high = false;
    v.complete = settings_.lanes[i].triggered;
    v.sample = cv_value(input.cv[settings_.lanes[i].source & 3]);
    v.allowed = true;
  }
}

uint8_t Engine::clock_ppqn() const {
  return settings_.external == Midi ? kMidiPpqn : ppqn_values[settings_.ppqn];
}

void Engine::set_locked_rate(uint64_t base, int64_t error, uint32_t interval) {
  // Correct gradually. Rephasing by jumping would duplicate or drop events.
  const int64_t correction = error / (int64_t{interval} * 4);
  const auto limit = static_cast<int64_t>(base / 8);
  set_rate(base + (correction < -limit ? -limit : correction > limit ? limit : correction));
}

void Engine::follow(const Input& input) {
  if (settings_.external != External || !input.clocked) return;
  const uint8_t ppqn = clock_ppqn();
  const uint32_t delta = input.clock_edge - last_edge_;
  const uint32_t fastest = (kCpuHz / 5) / ppqn; // 300 BPM
  const uint32_t slowest = (kCpuHz * 6) / ppqn; // 10 BPM
  if (seen_edge_ && delta < fastest * 9 / 10) return;

  if (seen_edge_ && delta <= slowest + slowest / 10) {
    pulse_ = (pulse_ + 1) % ppqn;
    interval_ = locked_ ? interval_ + (static_cast<int32_t>(delta) -
                                       static_cast<int32_t>(interval_)) / 4 : delta;
    const uint64_t base = kCycle / (uint64_t{interval_} * ppqn);
    const uint32_t age = input.now - input.clock_edge;
    const uint64_t measured = (master_phase_ -
                               uint64_t{age < kFrameCycles * 2 ? age : 0} * master_rate_) & kPhaseMask;
    const uint64_t ideal = (kCycle * pulse_) / ppqn;
    set_locked_rate(base, phase_error(ideal, measured), interval_);
    locked_ = true;
  } else {
    pulse_ = 0;
    locked_ = false;
    interval_ = 0;
    if (running_) reset_requested_ = true;
  }
  last_edge_ = input.clock_edge;
  seen_edge_ = true;
}

void Engine::midi_transport(uint8_t type, uint16_t position) {
  switch (type) {
    case MidiStart:
      midi_started_ = midi_armed_ = true;
      midi_wait_ = 0;
      midi_resume_ = midi_position_known_ = false;
      break;
    case MidiContinue:
      if (midi_position_known_) {
        // The song resumes mid-bar. Skip to the next quarter, then start there.
        midi_wait_ = static_cast<uint8_t>((4 - midi_position_ % 4) % 4 * 6);
        midi_started_ = midi_armed_ = true;
      } else if (!midi_started_) {
        midi_started_ = midi_armed_ = true;
      } else {
        midi_resume_ = true;
      }
      midi_position_known_ = false;
      break;
    case MidiPosition:
      midi_position_ = position;
      midi_position_known_ = true;
      break;
    case MidiStop:
      panel_run_ = false;
      midi_armed_ = midi_resume_ = midi_position_known_ = false;
      midi_wait_ = 0;
      break;
    default: break;
  }
}

// Each clock is timed by a USB poll, so arrivals carry about 1.3 ms of noise.
// An alpha-beta filter estimates the period and the filtered time of each
// clock. The phase correction aims at that estimate, not the raw arrival.
void Engine::follow_midi(const Input& input) {
  const uint32_t t = input.midi_time;
  bool downbeat = false;
  if (midi_wait_) {
    --midi_wait_;
  } else if (midi_armed_) {
    midi_armed_ = false;
    downbeat = true;
    panel_run_ = true;
  } else if (midi_resume_) {
    midi_resume_ = false;
    resuming_ = panel_run_ = true;
  }
  // The first clock after a dropout restarts the bar at pulse 0. The lanes
  // restart on their own because running_ was false during the dropout.
  const bool relock = !seen_edge_;
  if (downbeat) reset_requested_ = true;
  pulse_ = downbeat || relock ? 0 : static_cast<uint8_t>((pulse_ + 1) % kMidiPpqn);

  if (relock) {
    seen_edge_ = true;
    locked_ = midi_known_;
    last_edge_ = t;
    midi_pulses_ = 1;
    midi_filtered_ = 0;
    midi_count_ = 0;
    midi_outlier_ = false;
  } else if (!midi_known_) {
    // Measure the first period from raw spacing. Clocks that share a
    // timestamp are a bunch: they cover several pulses, so the spacing is
    // divided by that count.
    const uint32_t delta = t - last_edge_;
    if (delta == 0) {
      if (midi_pulses_ < 255) ++midi_pulses_;
    } else {
      const uint32_t period = delta / midi_pulses_;
      if (period >= kMidiMinClock && period <= kMidiMaxClock) {
        midi_period_ = int64_t{delta} << 8;
        midi_period_ /= midi_pulses_;
        midi_filtered_ = 0;
        midi_known_ = locked_ = true;
      }
      midi_pulses_ = 1;
      last_edge_ = t;
    }
  } else {
    const int64_t period = midi_period_;
    const int64_t dq = int64_t{static_cast<uint32_t>(t - last_edge_)} << 8;
    const int64_t predicted = midi_filtered_ + period;
    const int64_t err = dq - predicted;
    const int64_t magnitude = err < 0 ? -err : err;
    last_edge_ = t;
    if (dq < period / 2) {
      // A bunch shares one poll. Keep the schedule, take no correction.
      midi_filtered_ = -err;
      midi_outlier_ = false;
    } else if (magnitude > period && !midi_outlier_) {
      // Much too late. A stalled host returns its clocks in a bunch, whose first
      // clock arrives late, so keep the schedule and let the next clock decide.
      midi_filtered_ = -err;
      midi_outlier_ = true;
    } else if (magnitude > period / 4 && midi_outlier_) {
      // Late again: the tempo really changed. Reseed from the raw spacing.
      midi_period_ = clamp64(dq, kMidiMinClock << 8, kMidiMaxClock << 8);
      midi_filtered_ = 0;
      midi_count_ = 0;
      midi_outlier_ = false;
    } else {
      midi_outlier_ = magnitude > period / 4;
      if (midi_outlier_) midi_count_ = 0;
      const bool fast = midi_count_ < 24;
      midi_period_ = clamp64(period + err / (fast ? 64 : 1024),
                             kMidiMinClock << 8, kMidiMaxClock << 8);
      midi_filtered_ = -err + err / (fast ? 4 : 16);
      if (midi_count_ < 255) ++midi_count_;
    }
  }
  if (!midi_known_) return;

  interval_ = static_cast<uint32_t>(midi_period_ >> 8);
  const uint64_t base = kCycle / ((static_cast<uint64_t>(midi_period_) * kMidiPpqn) >> 8);
  int64_t error = 0;
  if (!downbeat && !relock) {
    // Age is signed: the filtered time may be slightly in the future, and the
    // whole age is compensated.
    const int64_t age = int64_t{static_cast<int32_t>(input.now - t)} - (midi_filtered_ >> 8);
    const uint64_t measured = (master_phase_ - static_cast<uint64_t>(age) * master_rate_) & kPhaseMask;
    const uint64_t ideal = (kCycle * pulse_) / kMidiPpqn;
    error = phase_error(ideal, measured);
  }
  set_locked_rate(base, error, interval_);
}

uint32_t Engine::ordinal(int lane) const {
  const uint32_t cycle = voices_[lane].render_cycle;
  const uint8_t loop = settings_.lanes[lane].loop;
  return loop ? cycle % loop : cycle;
}

GRID_RAM void Engine::update_lane(int index, uint32_t elapsed, const Input& input) {
  const Lane& lane = settings_.lanes[index];
  auto& v = voices_[index];
  uint8_t next_ratio = mod_value(lane, input, RateMod, lane.ratio, kRatioCount - 1);
  if (v.ratio != next_ratio) {
    v.ratio = next_ratio;
    set_lane_rate(index);
  }
  uint64_t increment = v.rate * elapsed;
  const int depth = mod_value(lane, input, FlexMod, lane.flex_amount, 100);
  if (lane.flex > Swing && depth) {
    const int position = ordinal(index) & 7;
    int curve = 0;
    switch (lane.flex) {
      case Human: curve = int(mix_seed(settings_.seed ^ ordinal(index) ^ (index * 7919)) & 127) - 64; break;
      case Faster: curve = position * 16 - 56; break;
      case Slower: curve = 56 - position * 16; break;
      case Hump: curve = 56 - (position < 4 ? 3 - position : position - 4) * 32; break;
      case Bounce: curve = 64 - (position < 4 ? position : 7 - position) * 40; break;
      default: break;
    }
    increment += (static_cast<int64_t>(increment >> 8) * (depth * curve / 100));
  }
  v.phase += increment;
  if (v.phase >= kCycle) {
    v.cycle += v.phase >> 56;
    v.phase &= kPhaseMask;
    v.complete = lane.triggered;
  }
  if (lane.triggered && input.fill && !previous_fill_) {
    v.phase = 0;
    ++v.cycle;
    v.sample = cv_value(input.cv[lane.source & 3]);
    v.complete = false;
  }
  if (lane.triggered && v.complete) {
    v.raw = 0;
    v.allowed = false;
    return;
  }
  uint16_t wave_phase = v.phase >> 40;
  uint32_t cycle = v.cycle;
  if (lane.flex == Swing && depth && !lane.triggered) {
    // Stretch the first cycle inside each two-cycle window, then shorten
    // the second to meet the next grid boundary exactly.
    const uint32_t position = ((cycle & 1u) << 16) | wave_phase;
    const uint32_t boundary = 65536 + (16384 * depth) / 100;
    cycle &= ~1u;
    if (position < boundary) {
      const uint32_t gain = (1u << 30) / boundary;
      wave_phase = (position * gain) >> 14;
    } else {
      ++cycle;
      const uint32_t gain = (1u << 30) / (131072u - boundary);
      wave_phase = ((position - boundary) * gain) >> 14;
    }
  }
  if (v.render_cycle != cycle) {
    v.render_cycle = cycle;
    v.sample = cv_value(input.cv[lane.source & 3]);
  }
  if (v.pattern_cycle != cycle) {
    const int shift = mod_value(lane, input, ShiftMod, lane.shift, 64);
    const uint32_t step = ordinal(index);
    const uint32_t rotation = shift + (lane.loop ? (cycle / lane.loop) * lane.loop_shift : 0);
    bool allowed = true;
    const auto steps = mod_value(lane, input, EuclidStepsMod, lane.steps, 64);
    if (steps) {
      const auto pad = mod_value(lane, input, PadMod, lane.pad, 64);
      const auto index_in_pattern = (step + rotation) % (steps + pad);
      const uint32_t hits = clamp(mod_value(lane, input, HitsMod, lane.hits, 64), 0, steps);
      allowed = index_in_pattern < steps && (index_in_pattern * hits) % steps < hits;
      if (!allowed && lane.ghost)
        allowed = mix_seed(settings_.seed + step + 7219 * index) % 100 < lane.ghost;
    }
    if (lane.loop && (step < lane.wake || step >= static_cast<uint32_t>(lane.loop - clamp(lane.nap, 0, lane.loop))))
      allowed = false;
    const uint16_t chance = mod_value(lane, input, ChanceMod, lane.chance, 100);
    if (chance < 100 && mix_seed(settings_.seed + step + 5119 * index) % 100 >= chance)
      allowed = false;
    v.allowed = allowed;
    v.pattern_cycle = cycle;
  }
  const uint16_t phase = mod_value(lane, input, PhaseMod, lane.phase, 99);
  v.raw = v.allowed ? render(index, wave_phase + phase * 65536u / 100, input) : 0;
}

GRID_RAM uint16_t Engine::render(int index, uint16_t phase, const Input& input) const {
  const Lane& lane = settings_.lanes[index];
  const auto& voice = voices_[index];
  if (lane.shape == Rising) return phase;
  if (lane.shape == Falling) return kFull - phase;
  if (lane.shape == Steps) return mix_seed(settings_.seed + ordinal(index) + index * 257) >> 16;
  if (lane.shape == Glide) {
    uint32_t step = ordinal(index);
    uint32_t next = lane.loop ? (step + 1) % lane.loop : step + 1;
    const int a = mix_seed(settings_.seed + step + index * 257) >> 16;
    const int b = mix_seed(settings_.seed + next + index * 257) >> 16;
    return a + ((int32_t{b - a} * (phase >> 1)) >> 15);
  }
  if (lane.shape == CVTrack) return voice.sample;
  const uint32_t width = mod_value(lane, input, WidthMod, lane.width, 100) * 65536u / 100;
  if (lane.shape == Pulse || lane.shape == SmoothPulse) {
    if (!width || width == 65536u) return width ? kFull : 0;
    const uint32_t sample = 1 + ((voice.rate * kFrameCycles + ((uint64_t{1} << 40) - 1)) >> 40);
    const uint32_t duty = clamp(width, sample, 65536u - sample);
    if (phase >= duty) return 0;
    if (lane.shape == Pulse) return kFull;
    const uint32_t ramp = (duty >> 3) + 1;
    const uint32_t edge = phase < duty - phase ? phase : duty - phase;
    return edge >= ramp ? kFull : (edge * kFull) / ramp;
  }
  if (lane.shape == Ratchet) {
    const int count = 2 + (width >> 14);
    return static_cast<uint16_t>(phase * count) < 32768 ? kFull : 0;
  }
  if (lane.shape == Exponential) return multiply(phase, phase);
  if (lane.shape == Logarithmic) return kFull - multiply(kFull - phase, kFull - phase);
  if (lane.shape == FlatTop) {
    const auto slope = clamp((65536u - width) / 2, 1, 32768);
    const auto edge = phase < 32768 ? phase : 65535 - phase;
    return edge >= slope ? kFull : (uint32_t{static_cast<unsigned>(edge)} * kFull) / slope;
  }
  const uint32_t knee = clamp(width, 1, 65535);
  const uint16_t triangle = phase < knee
      ? (uint32_t{phase} * kFull) / knee : (static_cast<uint32_t>(kFull - phase) * kFull) / (65536u - knee);
  if (lane.shape == Envelope) return multiply(triangle, triangle);
  if (lane.shape == Sine) return sine(triangle >> 1);
  return triangle;
}

GRID_RAM Frame Engine::tick(const Input& input) {
  const uint32_t elapsed = initialized_ ? input.now - previous_ : 0;
  initialized_ = true;
  previous_ = input.now;
  master_phase_ += master_rate_ * elapsed;
  beats_ += master_phase_ >> 56;
  master_phase_ &= kPhaseMask;
  if (settings_.external == Midi) {
    if (input.midi == MidiClock) follow_midi(input);
    else midi_transport(input.midi, input.position);
  } else {
    follow(input);
  }
  uint32_t timeout = interval_ ? interval_ * 3
      : (kCpuHz * 7) / clock_ppqn();
  if (settings_.external == Midi && timeout < kMidiDropout) timeout = kMidiDropout;
  if (seen_edge_ && input.now - last_edge_ > timeout) seen_edge_ = locked_ = false;
  const bool running = (panel_run_ || input.run_gate) && (!settings_.external || seen_edge_);
  // Continue resumes the lanes where they stopped. Only a real start resets them.
  const bool restart = running && ((!running_ && !resuming_) || reset_requested_ || input.reset);
  if (restart || input.reset) reset_phase(input);
  running_ = running;
  reset_requested_ = false;
  resuming_ = false;

  Frame result{};
  result.beat = beats_ & 3;
  result.running = running_;
  result.locked = locked_;
  result.tempo = locked_ ? (uint64_t{kCpuHz} * 6000) /
      (uint64_t{interval_} * clock_ppqn()) : settings_.tempo;
  for (int i = 0; i < kLaneCount; ++i) {
    if (running_) update_lane(i, restart ? 0 : elapsed, input);
  }
  // All cross operations read the pre-cross snapshot. Mutual routes have a
  // well-defined result and never recurse or depend on channel order.
  for (int i = 0; i < kLaneCount && running_; ++i) {
    const auto& lane = settings_.lanes[i];
    auto& v = voices_[i];
    if (lane.mute || !v.allowed) {
      v.smoothed = 0;
      continue;
    }
    const uint16_t a = lane.invert ? kFull - v.raw : v.raw;
    const uint16_t b = lane.source < kLaneCount ? voices_[lane.source].raw : cv_value(input.cv[lane.source - 4]);
    uint16_t value = a;
    switch (lane.cross) {
      case Mix: value = (uint32_t{a} + b) / 2; break;
      case Mask: value = b >= 32768 ? a : 0; break;
      case Multiply: value = multiply(a, b); break;
      case Minimum: value = a < b ? a : b; break;
      case Maximum: value = a > b ? a : b; break;
      case Add: value = clamp(int32_t{a} + b, 0, kFull); break;
      case Subtract: value = a > b ? a - b : 0; break;
      case SampleHold:
        if (input.fill && !previous_fill_) v.held = b;
        if (a >= 32768 && !v.sampled_high) v.held = b;
        v.sampled_high = a >= 32768;
        value = v.held;
        break;
      case Latch:
        if (a >= 32768 && !v.sampled_high) v.held ^= kFull;
        v.sampled_high = a >= 32768;
        value = b >= 32768 ? v.held : 0;
        break;
      case And: value = a & b; break;
      case Or: value = a | b; break;
      case Xor: value = a ^ b; break;
      default: break;
    }
    const int level = mod_value(lane, input, LevelMod, lane.level, 100);
    const int offset = mod_value(lane, input, OffsetMod, lane.offset + 100, 200) - 100;
    const int target = clamp(int32_t{value} * level / 100 + int32_t{kFull} * offset / 100, 0, kFull);
    const int slew = mod_value(lane, input, SlewMod, lane.slew, 100);
    if (slew) {
      const int span = 1 + (100 - slew) * (100 - slew) / 4;
      v.smoothed += clamp(target - v.smoothed, -span, span);
    } else {
      v.smoothed = target;
    }
    result.pitch[i] = quantize(uint32_t{v.smoothed} * kMaxOutputPitch / kFull,
                               lane.scale, mod_value(lane, input, RootMod, lane.root, 11));
  }
  previous_fill_ = input.fill;
  return result;
}

} // namespace grid
