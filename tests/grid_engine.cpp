#include "grid/Engine.h"
#include "grid/Midi.h"
#include "grid/Scope.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace grid;

namespace {
void internal_precision() {
  Engine engine;
  Settings settings;
  settings.tempo = 12737;
  settings.lanes[1].ratio = 20; // x3
  settings.lanes[2].ratio = 10; // /8
  engine.apply(settings);
  engine.toggle();

  constexpr uint32_t start = UINT32_MAX - 10000;
  constexpr uint64_t duration = 90ull * kCpuHz;
  const uint64_t quarter = (6000ull * kCpuHz + settings.tempo / 2) / settings.tempo;
  std::array<bool, 4> previous{};
  std::array<uint32_t, 4> edges{};
  uint32_t worst = 0;
  for (uint64_t t = 0; t <= duration; t += kFrameCycles) {
    const auto frame = engine.tick({uint32_t(start + t), 0, false, false, false, false, {}});
    assert(frame.running);
    for (int channel = 0; channel < 4; ++channel) {
      const bool high = frame.pitch[channel] > 0;
      if (high && !previous[channel]) {
        const uint64_t expected = channel == 1 ? quarter * edges[channel] / 3
            : channel == 2 ? quarter * edges[channel] * 8 : quarter * edges[channel];
        const uint64_t error = t > expected ? t - expected : expected - t;
        assert(error <= kFrameCycles + 2);
        if (error > worst) worst = error;
        ++edges[channel];
      }
      previous[channel] = high;
    }
  }
  assert(edges[0] == edges[3] && edges[0] > 180 && edges[1] > 540 && edges[2] > 20);
  std::printf("Internal clock: 90 seconds across DWT rollover, max scheduled edge error %.3f us\n",
              double(worst) / (kCpuHz / 1000000));
}

void swing_preserves_downbeats() {
  Settings settings;
  settings.lanes[0].flex = Swing;
  settings.lanes[0].flex_amount = 100;
  settings.lanes[1].triggered = 1;
  Engine engine;
  engine.apply(settings);
  engine.toggle();
  constexpr uint32_t quarter = kCpuHz / 2;
  bool high = false;
  unsigned edges = 0;
  bool one_shot = false;
  for (uint32_t t = 0; t < 10 * quarter; t += kFrameCycles) {
    const Frame frame = engine.tick({t, 0, false, false, false,
                                    t >= quarter && t < quarter + kFrameCycles, {}});
    if (frame.pitch[0] && !high) {
      const uint32_t expected = edges * quarter + (edges & 1 ? quarter / 4 : 0);
      assert(t >= expected && t - expected <= kFrameCycles);
      ++edges;
    }
    high = frame.pitch[0];
    if (t < quarter || t >= quarter * 2) assert(frame.pitch[1] == 0);
    if (t >= quarter && frame.pitch[1]) one_shot = true;
  }
  assert(edges == 10 && one_shot);
  std::puts("Swing: offbeat moves while downbeats stay on grid. One-shot waits for its trigger.");
}

void external_lock() {
  Engine engine;
  Settings settings;
  settings.external = 1;
  settings.ppqn = 5; // 24 PPQN
  engine.apply(settings);
  engine.toggle();
  constexpr uint32_t period = kCpuHz / 56; // 140 BPM at 24 PPQN
  constexpr uint32_t start = 1321;
  uint32_t next = start, pulses = 0, edges = 0;
  uint32_t final_edge = 0;
  bool high = false;
  for (uint32_t t = 0; t < start + period * 280; t += kFrameCycles) {
    const bool incoming = pulses < 270 && t >= next;
    Frame frame = engine.tick({t, next, incoming, false, false, false, {}});
    if (incoming) {
      ++pulses;
      next = start + pulses * period;
    }
    if (pulses > 90 && pulses < 268) {
      assert(frame.locked && frame.tempo >= 13999 && frame.tempo <= 14001);
    }
    if (frame.pitch[0] > 0 && !high) {
      ++edges;
      final_edge = t;
    }
    if (t >= start + period * 274) assert(!frame.running && !frame.locked);
    high = frame.pitch[0] > 0;
  }
  assert(edges == 12);
  const uint32_t predicted = start + 11 * 24 * period;
  const int32_t error = static_cast<int32_t>(final_edge - predicted);
  assert(error >= -12000 && error <= 12000);
  std::printf("External clock: 24 PPQN lock at 140 BPM, final beat error %.3f us, dropout stopped outputs\n",
              double(error) / (kCpuHz / 1000000));
}

void fastest_clock_and_trim() {
  Settings settings;
  settings.tempo = 30000;
  settings.trim_ppm = 400;
  settings.lanes[1].ratio = kRatioCount - 1; // x192
  settings.lanes[1].width = 1;
  Engine engine;
  engine.apply(settings);
  engine.toggle();
  const uint32_t beat = ((kCpuHz / 5) * 1000000ull + 500200) / 1000400;
  bool high = false;
  unsigned beats = 0, pulses = 0;
  bool fast_high = false;
  for (uint32_t t = 0; t < beat * 5; t += kFrameCycles) {
    const auto frame = engine.tick({t, 0, false, false, false, false, {}});
    if (frame.pitch[0] && !high) {
      const auto expected = beats * beat;
      assert(t >= expected && t - expected <= kFrameCycles);
      ++beats;
    }
    if (frame.pitch[1] && !fast_high) ++pulses;
    fast_high = frame.pitch[1];
    high = frame.pitch[0];
  }
  if (beats != 5 || pulses != 960)
    std::fprintf(stderr, "Expected 5 beats and 960 pulses. Observed %u beats and %u pulses.\n", beats, pulses);
  assert(beats == 5 && pulses == 960);
  std::puts("Clock trim: +400 ppm applied. x192 at 300 BPM retained every narrow pulse.");
}

void modulation() {
  Settings settings;
  settings.lanes[0].steps = 8;
  settings.lanes[0].hits = 3;
  settings.lanes[0].loop = 8;
  settings.lanes[1].shape = Steps;
  settings.lanes[1].loop = 4;
  settings.lanes[1].scale = Major;
  settings.lanes[2].shape = CVTrack;
  settings.lanes[2].source = 4;
  settings.lanes[3].shape = Pulse;
  settings.lanes[3].cross = SampleHold;
  settings.lanes[3].source = 4;
  Engine engine;
  engine.apply(settings);
  engine.toggle();

  std::array<int, 16> rhythm{}, notes{};
  constexpr uint32_t quarter = kCpuHz / 2;
  for (uint32_t t = 0; t < quarter * 16; t += kFrameCycles) {
    const std::array<int16_t, 4> cv = {1536, 0, 0, 0};
    const Frame frame = engine.tick({t, 0, false, t == 0, false, false, {cv[0], cv[1], cv[2], cv[3]}});
    if (t % quarter != quarter / 10) continue;
    const auto index = t / quarter;
    rhythm[index] = frame.pitch[0] > 0;
    notes[index] = frame.pitch[1];
    assert(frame.pitch[1] % 128 == 0);
    assert(frame.pitch[2] == 1535 || frame.pitch[2] == 1536);
    assert(frame.pitch[3] == frame.pitch[2]);
    if (index >= 4) assert(notes[index] == notes[index - 4]);
    if (index >= 8) assert(rhythm[index] == rhythm[index - 8]);
  }
  int hits = 0;
  for (auto hit : rhythm) hits += hit;
  assert(hits == 6);
  std::puts("Modulation: Euclidean count, seeded loop, scale quantization and both sample-and-hold paths");
}

void scope_capture() {
  Scope scope;
  // Roll: 1 s window, 10 ms columns. One 25 us pulse must survive.
  scope.configure(5, 0);
  assert(scope.prepare() == 0);
  for (int t = 0; t < 400 * 130; ++t) {
    const int16_t pitch[] = {int16_t(t == 400 * 100 + 7 ? kMaxOutputPitch : 0), 1536, -20, 7680};
    scope.sample(pitch);
    if (t == 400 * 10) assert(scope.prepare() == 10);
  }
  assert(scope.prepare() == kScopeColumns);
  for (int i = 0; i < kScopeColumns; ++i) {
    assert(scope.column(0, i).low == 0 && scope.column(0, i).high == (i == 70 ? 255 : 0));
    assert(scope.column(1, i).low == 51 && scope.column(1, i).high == 51);
    assert(scope.column(2, i).high == 0 && scope.column(3, i).low == 255);
  }

  // Sweep: 100 ms window, 1 V square with a 50 ms period. Once the level has
  // adapted, each sweep starts on a rising edge. A held front never changes.
  scope.configure(2, 2);
  int sweeps = 0;
  for (int t = 0; t < 400000; ++t) {
    const int16_t pitch[] = {0, 0, int16_t(t % 2000 >= 1000 ? 1536 : 0), 0};
    scope.sample(pitch);
    if (t % 5000 || !scope.prepare()) continue;
    if (++sweeps < 12) continue;
    assert(scope.column(2, 0).low == 0 && scope.column(2, 0).high == 51);
    assert(scope.column(2, 10).low == 51 && scope.column(2, 35).high == 0);
    assert(scope.column(2, 60).low == 51 && scope.column(2, 85).high == 0);
  }
  assert(sweeps > 12);

  // A flat output still produces a sweep.
  scope.configure(0, 0);
  const int16_t flat[] = {3072, 0, 0, 0};
  for (int t = 0; t < 42000; ++t) scope.sample(flat);
  assert(scope.prepare() == kScopeColumns && scope.column(0, 50).low == 102);
  std::puts("Scope: narrow pulse kept in roll mode, sweeps trigger on the edge, flat outputs auto-trigger");
}

// MIDI clock. The poll timestamps every event, so these tests feed the engine
// the way the firmware does: a 1 ms USB frame plus up to 300 us of poll delay,
// pushed into MidiQueue when seen and popped at most one per 25 us slot.

struct Rng {
  uint64_t state;
  uint64_t next() {
    uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  uint32_t below(uint32_t n) { return static_cast<uint32_t>(next() % n); }
};

constexpr uint64_t kMs = kCpuHz / 1000;
// 25 ms before the 32-bit cycle counter wraps, so every run crosses it.
constexpr uint64_t kOrigin = (uint64_t{1} << 32) - 3000000;

struct Scheduled {
  uint64_t arrival;
  MidiEvent event;
};

// Clocks are 24 per quarter. Arrival is the next 1 ms frame plus poll delay.
uint64_t deliver_clock(std::vector<Scheduled>& schedule, uint64_t true_time, Rng& rng) {
  const uint64_t frame = (true_time + kMs - 1) / kMs * kMs;
  const uint64_t arrival = frame + rng.below(36001);
  schedule.push_back({arrival, {MidiClock, 0, static_cast<uint32_t>(arrival)}});
  return arrival;
}

void deliver_event(std::vector<Scheduled>& schedule, uint64_t arrival, uint8_t type,
                   uint16_t position = 0) {
  schedule.push_back({arrival, {type, position, static_cast<uint32_t>(arrival)}});
}

void sort_schedule(std::vector<Scheduled>& schedule) {
  std::stable_sort(schedule.begin(), schedule.end(),
                   [](const Scheduled& a, const Scheduled& b) { return a.arrival < b.arrival; });
}

// Feeds the schedule to the engine, one slot at a time.
template <typename Visit>
void run_midi(Engine& engine, const std::vector<Scheduled>& schedule, uint64_t from,
              uint64_t to, Visit visit) {
  MidiQueue queue;
  size_t next = 0;
  for (uint64_t t = from; t < to; t += kFrameCycles) {
    while (next < schedule.size() && schedule[next].arrival <= t) {
      if (!queue.push(schedule[next].event)) {
        std::fprintf(stderr, "MIDI queue overflowed in test feed\n");
        std::abort();
      }
      ++next;
    }
    Input input{};
    input.now = static_cast<uint32_t>(t);
    MidiEvent event{};
    if (queue.pop(event)) {
      input.midi = event.type;
      input.position = event.position;
      input.midi_time = event.time;
    }
    visit(t, engine.tick(input));
  }
}

struct Edges {
  bool high = false;
  std::vector<uint64_t> rising;
  void feed(uint64_t t, const Frame& frame) {
    const bool now_high = frame.pitch[0] > 0;
    if (now_high && !high) rising.push_back(t);
    high = now_high;
  }
};

double beat_error_us(uint64_t edge, double ideal) {
  return (static_cast<double>(edge) - ideal) / (kCpuHz / 1000000);
}

void midi_lock(uint32_t bpm) {
  Rng rng{bpm};
  const double period = 2.5 * kCpuHz / bpm; // cycles per clock
  const uint64_t downbeat = kOrigin + 10 * kMs;
  const uint64_t end = downbeat + 60ull * kCpuHz;
  std::vector<Scheduled> schedule;
  deliver_event(schedule, downbeat - 5 * kMs, MidiStart);
  uint64_t delay_sum = 0, clocks = 0, beats = 0, first_arrival = 0;
  std::vector<uint64_t> true_times;
  for (uint64_t k = 0;; ++k) {
    const uint64_t true_time = downbeat + static_cast<uint64_t>(k * period + 0.5);
    if (true_time >= end) break;
    const uint64_t arrival = deliver_clock(schedule, true_time, rng);
    if (!k) first_arrival = arrival;
    delay_sum += arrival - true_time;
    true_times.push_back(true_time);
    ++clocks;
    if (k % 24 == 0) ++beats;
  }
  sort_schedule(schedule);
  const double mean_delay = static_cast<double>(delay_sum) / static_cast<double>(clocks);

  Engine engine;
  Settings settings;
  settings.external = Midi;
  engine.apply(settings);
  Edges edges;
  // Stop at the last clock period: past it the lanes free-run into beat 120.
  run_midi(engine, schedule, kOrigin, end,
           [&](uint64_t t, const Frame& frame) { edges.feed(t, frame); });

  // Every beat exactly once, and the downbeat lands on the Start clock.
  assert(edges.rising.size() == beats);
  assert(edges.rising[0] >= first_arrival && edges.rising[0] <= first_arrival + kFrameCycles);

  double worst = 0, spread_low = 1e30, spread_high = -1e30;
  for (size_t m = 4; m < edges.rising.size(); ++m) {
    const double ideal = static_cast<double>(downbeat) + m * 24.0 * period + mean_delay;
    const double error = std::fabs(beat_error_us(edges.rising[m], ideal));
    if (error > worst) worst = error;
    if (m + 1 < edges.rising.size()) {
      const double interval = beat_error_us(edges.rising[m + 1] - edges.rising[m], 0);
      spread_low = std::min(spread_low, interval);
      spread_high = std::max(spread_high, interval);
    }
  }
  assert(worst <= kMs / (kCpuHz / 1000000));
  std::printf("MIDI %u BPM: %zu beats over 60 s across DWT rollover, worst beat error %.3f us, "
              "beat interval spread %.3f us\n",
              bpm, edges.rising.size(), worst, spread_high - spread_low);
}

// Stop mid-beat, keep clocking, then Continue. Lanes resume where they
// stopped: no reset, so the next edge is the rest of the beat.
void midi_stop_continue() {
  Rng rng{7};
  const double period = 2.5 * kCpuHz / 120;
  const uint64_t downbeat = kOrigin + 10 * kMs;
  std::vector<Scheduled> schedule;
  deliver_event(schedule, downbeat - 5 * kMs, MidiStart);
  std::vector<uint64_t> arrival;
  for (uint64_t k = 0; k < 230; ++k) {
    arrival.push_back(deliver_clock(schedule, downbeat + static_cast<uint64_t>(k * period + 0.5), rng));
  }
  // Stop at beat phase 0.75, where the output is low, so the resume is quiet.
  const uint64_t stop_at = arrival[114] + 1;
  const uint64_t continue_at = arrival[150] + 1;
  deliver_event(schedule, stop_at, MidiStop);
  deliver_event(schedule, continue_at, MidiContinue);
  sort_schedule(schedule);

  Engine engine;
  Settings settings;
  settings.external = Midi;
  engine.apply(settings);
  Edges edges;
  bool stopped = false;
  bool ran_while_stopped = false;
  uint64_t stop_delay = 0;
  run_midi(engine, schedule, kOrigin, downbeat + 230 * static_cast<uint64_t>(period), [&](uint64_t t, const Frame& frame) {
    edges.feed(t, frame);
    if (stopped && t < continue_at && frame.running) ran_while_stopped = true;
    if (t >= stop_at && !stopped && !frame.running) {
      stopped = true;
      stop_delay = t - stop_at;
      assert(frame.pitch[0] == 0 && frame.pitch[1] == 0);
    }
  });
  // The Stop waits behind the clock that arrived just before it: one pop per
  // slot. It still takes effect within two slots.
  assert(stopped && !ran_while_stopped && stop_delay <= 2 * kFrameCycles);
  for (uint64_t edge : edges.rising) assert(edge < stop_at || edge >= continue_at);

  // Beat 4 started at clock 96. The last quarter of it resumes on the first
  // clock after Continue, which is what starts the lanes.
  const double beat = 24 * period;
  const double expected = static_cast<double>(arrival[151]) +
      (static_cast<double>(edges.rising[4]) + beat - static_cast<double>(stop_at));
  uint64_t resumed = 0;
  for (uint64_t edge : edges.rising) {
    if (edge >= continue_at) { resumed = edge; break; }
  }
  const double error = std::fabs(beat_error_us(resumed, expected));
  assert(error <= kMs / (kCpuHz / 1000000));
  std::printf("MIDI Stop/Continue: stopped within %.2f us of the message, resumed %.3f us from the lane phase, no reset\n",
              static_cast<double>(stop_delay) / (kCpuHz / 1000000), error);
}

// Continue after Position 5 skips 18 clocks (to sixteenth 8), then the 19th
// clock is the downbeat.
void midi_position_continue() {
  Rng rng{11};
  const double period = 2.5 * kCpuHz / 120;
  const uint64_t downbeat = kOrigin + 10 * kMs;
  std::vector<Scheduled> schedule;
  deliver_event(schedule, downbeat - 5 * kMs, MidiStart);
  std::vector<uint64_t> arrival;
  for (uint64_t k = 0; k < 80; ++k) {
    arrival.push_back(deliver_clock(schedule, downbeat + static_cast<uint64_t>(k * period + 0.5), rng));
  }
  const uint64_t stop_at = arrival[31] + 1;
  deliver_event(schedule, stop_at, MidiStop);
  deliver_event(schedule, stop_at + 1, MidiPosition, 5);
  const uint64_t continue_at = arrival[40] + 1;
  deliver_event(schedule, continue_at, MidiContinue);
  sort_schedule(schedule);
  const uint64_t landing = arrival[59];

  Engine engine;
  Settings settings;
  settings.external = Midi;
  engine.apply(settings);
  Edges edges;
  bool early = false;
  run_midi(engine, schedule, kOrigin, landing + 2 * kMs, [&](uint64_t t, const Frame& frame) {
    edges.feed(t, frame);
    // Stop may wait one slot behind a clock (see midi_stop_continue).
    if (t > stop_at + 2 * kFrameCycles && t < landing && frame.running) early = true;
  });
  assert(!early);
  uint64_t first_after = 0;
  for (uint64_t edge : edges.rising) {
    if (edge > stop_at) { first_after = edge; break; }
  }
  assert(first_after >= landing && first_after <= landing + kFrameCycles);
  std::printf("MIDI Position 5 + Continue: downbeat on clock 19 after Continue, %.3f us after its arrival\n",
              static_cast<double>(first_after - landing) / (kCpuHz / 1000000));
}

// 120 to 140 BPM. Relock within 8 beats, one edge per beat, no missing beats.
void midi_tempo_jump() {
  Rng rng{140};
  const double slow = 2.5 * kCpuHz / 120;
  const double fast = 2.5 * kCpuHz / 140;
  const uint64_t downbeat = kOrigin + 10 * kMs;
  const uint64_t jump_clock = 192;   // 8 beats at 120 BPM
  const uint64_t clocks = jump_clock + 384; // then 16 beats at 140 BPM
  std::vector<Scheduled> schedule;
  deliver_event(schedule, downbeat - 5 * kMs, MidiStart);
  std::vector<uint64_t> true_times;
  uint64_t delay_sum = 0;
  for (uint64_t k = 0; k < clocks; ++k) {
    const double offset = k < jump_clock ? k * slow
        : jump_clock * slow + (k - jump_clock) * fast;
    const uint64_t true_time = downbeat + static_cast<uint64_t>(offset + 0.5);
    const uint64_t arrival = deliver_clock(schedule, true_time, rng);
    delay_sum += arrival - true_time;
    true_times.push_back(true_time);
  }
  sort_schedule(schedule);
  const double mean_delay = static_cast<double>(delay_sum) / static_cast<double>(clocks);

  Engine engine;
  Settings settings;
  settings.external = Midi;
  engine.apply(settings);
  Edges edges;
  run_midi(engine, schedule, kOrigin, true_times.back() + 2 * kMs,
           [&](uint64_t t, const Frame& frame) { edges.feed(t, frame); });

  // No beat is dropped or doubled: one edge per pulse-0 clock.
  assert(edges.rising.size() == clocks / 24);
  double relock_worst = 0, after_worst = 0;
  for (size_t m = 0; m < edges.rising.size(); ++m) {
    const uint64_t k = m * 24;
    const double offset = k < jump_clock ? k * slow : jump_clock * slow + (k - jump_clock) * fast;
    const double ideal = static_cast<double>(downbeat) + offset + mean_delay;
    const double error = std::fabs(beat_error_us(edges.rising[m], ideal));
    if (m >= 8 && m < 16 && error > relock_worst) relock_worst = error;
    if (m >= 16 && error > after_worst) after_worst = error;
  }
  assert(after_worst <= kMs / (kCpuHz / 1000000));
  std::printf("MIDI tempo jump 120 to 140 BPM: %zu beats, none missing or doubled, worst error %.3f us while relocking, %.3f us after 8 beats\n",
              edges.rising.size(), relock_worst, after_worst);
}

// Clock stops for longer than 500 ms, then resumes on a bar downbeat. Outputs
// keep free-running until the timeout, then stop and restart at pulse 0.
void midi_dropout() {
  Rng rng{5};
  const double period = 2.5 * kCpuHz / 120;
  const uint64_t downbeat = kOrigin + 10 * kMs;
  std::vector<Scheduled> schedule;
  deliver_event(schedule, downbeat - 5 * kMs, MidiStart);
  std::vector<uint64_t> arrival(336, 0);
  uint64_t delay_sum = 0, clocks = 0;
  std::vector<uint64_t> true_of(336, 0);
  for (uint64_t k = 0; k < 336; ++k) {
    if (k >= 96 && k < 240) continue;
    const uint64_t true_time = downbeat + static_cast<uint64_t>(k * period + 0.5);
    arrival[k] = deliver_clock(schedule, true_time, rng);
    true_of[k] = true_time;
    delay_sum += arrival[k] - true_time;
    ++clocks;
  }
  sort_schedule(schedule);
  const double mean_delay = static_cast<double>(delay_sum) / static_cast<double>(clocks);

  Engine engine;
  Settings settings;
  settings.external = Midi;
  engine.apply(settings);
  Edges edges;
  // MIDI counts a dropout after max(3 periods, 500 ms): 500 ms here.
  const uint64_t gap_start = arrival[95] + kCpuHz / 2 + 2 * kFrameCycles;
  const uint64_t gap_end = arrival[240];
  bool gap_running = false;
  run_midi(engine, schedule, kOrigin, arrival[335] + 2 * kMs, [&](uint64_t t, const Frame& frame) {
    edges.feed(t, frame);
    if (t > gap_start && t < gap_end && frame.running) gap_running = true;
  });
  assert(!gap_running);
  // Beats 0, 24, 48, 72 and 96 (free-run inside the 500 ms timeout), then
  // 240-312 after the gap.
  assert(edges.rising.size() == 5 + 4);
  for (uint64_t edge : edges.rising) assert(edge <= gap_start || edge >= gap_end);
  const double resumed_at = static_cast<double>(edges.rising[5]) - static_cast<double>(gap_end);
  assert(std::fabs(resumed_at) <= kFrameCycles);
  double worst = 0;
  for (size_t j = 0; j < 4; ++j) {
    const double ideal = static_cast<double>(true_of[240 + 24 * j]) + mean_delay;
    const double error = std::fabs(beat_error_us(edges.rising[5 + j], ideal));
    if (error > worst) worst = error;
  }
  assert(worst <= kMs / (kCpuHz / 1000000));
  std::printf("MIDI dropout: outputs stopped in the gap, restarted at pulse 0 on the first clock back, worst beat error %.3f us\n",
              worst);
}

// Clocks arrive in pairs that share one timestamp. Lock must hold and every
// pulse-0 clock must still give exactly one edge.
void midi_bunched_pairs() {
  Rng rng{21};
  const double period = 2.5 * kCpuHz / 140;
  const uint64_t downbeat = kOrigin + 10 * kMs;
  const uint64_t end = downbeat + 20ull * kCpuHz;
  std::vector<Scheduled> schedule;
  deliver_event(schedule, downbeat - 5 * kMs, MidiStart);
  uint64_t clocks = 0;
  for (uint64_t k = 0;; k += 2) {
    const uint64_t second = downbeat + static_cast<uint64_t>((k + 1) * period + 0.5);
    if (second >= end) break;
    const uint64_t arrival = deliver_clock(schedule, second, rng);
    deliver_event(schedule, arrival, MidiClock); // partner shares the poll
    clocks += 2;
  }
  sort_schedule(schedule);

  Engine engine;
  Settings settings;
  settings.external = Midi;
  engine.apply(settings);
  Edges edges;
  bool lost_lock = false;
  uint32_t tempo = 0;
  run_midi(engine, schedule, kOrigin, end + 2 * kMs, [&](uint64_t t, const Frame& frame) {
    edges.feed(t, frame);
    if (t > downbeat + 2 * kCpuHz && !frame.locked) lost_lock = true;
    tempo = frame.tempo;
  });
  assert(!lost_lock);
  assert(edges.rising.size() == (clocks + 23) / 24); // pulses 0, 24, ... below clocks
  assert(tempo >= 13900 && tempo <= 14100);
  std::printf("MIDI bunched pairs at 140 BPM: locked throughout, %zu beats, one edge per pulse 0, tempo %.2f BPM\n",
              edges.rising.size(), tempo / 100.0);
}

// Loads a setup with another ppqn while MIDI-locked. Only a source change
// reconfigures the clock, so every beat edge survives the load.
void midi_ppqn_load_keeps_lock() {
  Rng rng{64};
  const double period = 2.5 * kCpuHz / 120;
  const uint64_t downbeat = kOrigin + 10 * kMs;
  const uint64_t change_at = downbeat + 4 * kCpuHz;
  const uint64_t end = downbeat + 12 * kCpuHz;
  std::vector<Scheduled> schedule;
  deliver_event(schedule, downbeat - 5 * kMs, MidiStart);
  uint64_t delay_sum = 0, clocks = 0;
  std::vector<uint64_t> true_times;
  for (uint64_t k = 0;; ++k) {
    const uint64_t true_time = downbeat + static_cast<uint64_t>(k * period + 0.5);
    if (true_time >= end) break;
    delay_sum += deliver_clock(schedule, true_time, rng) - true_time;
    true_times.push_back(true_time);
    ++clocks;
  }
  sort_schedule(schedule);
  const double mean_delay = static_cast<double>(delay_sum) / static_cast<double>(clocks);

  Engine engine;
  Settings settings;
  settings.external = Midi;
  engine.apply(settings);
  Settings loaded = settings;
  loaded.ppqn = 5;            // 24 PPQN: a different grid from the default 1
  loaded.lanes[1].shape = Triangle;
  bool done = false, lost_lock = false;
  Edges edges;
  run_midi(engine, schedule, kOrigin, end, [&](uint64_t t, const Frame& frame) {
    edges.feed(t, frame);
    if (!done && t >= change_at) {
      done = true;
      engine.apply(loaded);
    }
    if (t > downbeat + 100 * kMs && !frame.locked) lost_lock = true; // lock needs clock 2
  });
  assert(done && !lost_lock);
  assert(edges.rising.size() == (clocks + 23) / 24);
  double worst = 0;
  for (size_t m = 4; m < edges.rising.size(); ++m) {
    const double ideal = static_cast<double>(downbeat) + m * 24.0 * period + mean_delay;
    const double error = std::fabs(beat_error_us(edges.rising[m], ideal));
    if (error > worst) worst = error;
  }
  assert(worst <= kMs / (kCpuHz / 1000000));
  std::printf("MIDI load with another ppqn while locked: lock kept, %zu beats, none missing or doubled, worst error %.3f us\n",
              edges.rising.size(), worst);
}

// A stalled USB host holds every clock for 200 ms, then delivers them in one
// poll: one per slot, all with the same timestamp. The master keeps running,
// so the outputs never stop, no beat is doubled or missing, and the beats are
// back on the line within 8 beats.
void midi_stalled_bunch() {
  Rng rng{71};
  const double period = 2.5 * kCpuHz / 120;
  const uint64_t downbeat = kOrigin + 10 * kMs;
  const uint64_t stall_start = downbeat + static_cast<uint64_t>(48 * period);
  const uint64_t stall_end = stall_start + 200 * kMs;
  const uint64_t clocks = 24 * 16;
  std::vector<Scheduled> schedule;
  deliver_event(schedule, downbeat - 5 * kMs, MidiStart);
  uint64_t delay_sum = 0, delivered = 0, held = 0;
  for (uint64_t k = 0; k < clocks; ++k) {
    const uint64_t true_time = downbeat + static_cast<uint64_t>(k * period + 0.5);
    if (true_time >= stall_start && true_time < stall_end) {
      deliver_event(schedule, stall_end, MidiClock);
      ++held;
    } else {
      delay_sum += deliver_clock(schedule, true_time, rng) - true_time;
      ++delivered;
    }
  }
  sort_schedule(schedule);
  const double mean_delay = static_cast<double>(delay_sum) / static_cast<double>(delivered);
  assert(held >= 9 && held <= 11);

  Engine engine;
  Settings settings;
  settings.external = Midi;
  engine.apply(settings);
  Edges edges;
  bool stopped = false, lost_lock = false;
  uint32_t tempo = 0;
  // Stop at the last clock: past it the lanes free-run into the next beat.
  run_midi(engine, schedule, kOrigin, downbeat + static_cast<uint64_t>((clocks - 1) * period) + 2 * kMs,
           [&](uint64_t t, const Frame& frame) {
             edges.feed(t, frame);
             // Lock needs the second clock, so the checks start after 100 ms.
             if (t > downbeat + 100 * kMs && !frame.running) stopped = true;
             if (t > downbeat + 100 * kMs && !frame.locked) lost_lock = true;
             tempo = frame.tempo;
           });
  assert(!stopped && !lost_lock);
  assert(edges.rising.size() == clocks / 24); // one edge per pulse 0, none doubled
  // Beat 8 after the stall is the first that must be back on the line.
  const size_t settled = static_cast<size_t>((stall_end - downbeat) / (24 * period)) + 8;
  double worst = 0, worst_settled = 0;
  for (size_t m = 0; m < edges.rising.size(); ++m) {
    const double ideal = static_cast<double>(downbeat) + m * 24.0 * period + mean_delay;
    const double error = std::fabs(beat_error_us(edges.rising[m], ideal));
    if (error > worst) worst = error;
    if (m >= settled && error > worst_settled) worst_settled = error;
  }
  assert(worst_settled <= kMs / (kCpuHz / 1000000));
  assert(tempo >= 11950 && tempo <= 12050);
  std::printf("MIDI stalled 200 ms and delivered in one poll: running throughout, %zu beats, none doubled or missing, worst error %.3f us, %.3f us after beat %zu\n",
              edges.rising.size(), worst, worst_settled, settled);
}

// Without Start, clocks alone do nothing until the Up button toggles run.
void midi_clock_without_start() {
  Rng rng{33};
  const double period = 2.5 * kCpuHz / 120;
  const uint64_t downbeat = kOrigin + 10 * kMs;
  std::vector<Scheduled> schedule;
  for (uint64_t k = 0; k < 24 * 12; ++k) {
    deliver_clock(schedule, downbeat + static_cast<uint64_t>(k * period + 0.5), rng);
  }
  sort_schedule(schedule);
  const uint64_t toggle_at = downbeat + 24 * 4 * static_cast<uint64_t>(period);

  Engine engine;
  Settings settings;
  settings.external = Midi;
  engine.apply(settings);
  Edges edges;
  bool toggled = false, ran_before = false;
  run_midi(engine, schedule, kOrigin, downbeat + 24 * 12 * static_cast<uint64_t>(period) + 2 * kMs,
           [&](uint64_t t, const Frame& frame) {
             edges.feed(t, frame);
             if (!toggled && frame.running) ran_before = true;
             if (!toggled && t >= toggle_at) {
               toggled = true;
               engine.toggle();
             }
           });
  assert(!ran_before && toggled);
  assert(edges.rising.size() >= 8);
  for (size_t m = 2; m + 1 < edges.rising.size(); ++m) {
    const double interval = beat_error_us(edges.rising[m + 1] - edges.rising[m], 24 * period) ;
    assert(std::fabs(interval) <= kMs / (kCpuHz / 1000000));
  }
  std::printf("MIDI clock without Start: silent until toggle(), then %zu beats at the clock tempo\n",
              edges.rising.size());
}

// Internal ignores MIDI. External never runs without its own TR1 clock.
void midi_ignored_by_internal_and_external() {
  Rng rng{44};
  const double period = 2.5 * kCpuHz / 174;
  const uint64_t origin = kOrigin;
  std::vector<Scheduled> schedule;
  deliver_event(schedule, origin + kMs, MidiStart);
  for (uint64_t k = 0; k < 4176; ++k) {
    deliver_clock(schedule, origin + 10 * kMs + static_cast<uint64_t>(k * period + 0.5), rng);
  }
  deliver_event(schedule, origin + 5 * kCpuHz, MidiStop);
  sort_schedule(schedule);
  const uint64_t end = origin + 10 * kCpuHz;

  Engine internal;
  Settings settings;
  internal.apply(settings);
  internal.toggle();
  Edges internal_edges;
  bool internal_stopped = false;
  run_midi(internal, schedule, origin, end, [&](uint64_t t, const Frame& frame) {
    internal_edges.feed(t, frame);
    if (!frame.running || frame.tempo != 12000) internal_stopped = true;
  });
  assert(!internal_stopped);
  assert(internal_edges.rising.size() >= 19 && internal_edges.rising.size() <= 21);

  Engine external;
  Settings external_settings;
  external_settings.external = External;
  external.apply(external_settings);
  external.toggle();
  Edges external_edges;
  bool external_ran = false;
  run_midi(external, schedule, origin, end, [&](uint64_t t, const Frame& frame) {
    external_edges.feed(t, frame);
    if (frame.running) external_ran = true;
  });
  assert(!external_ran && external_edges.rising.empty());
  std::puts("MIDI ignored by Internal (keeps running at 120 BPM through Stop) and by External (never runs without TR1)");
}

void midi_queue_order() {
  MidiQueue queue;
  for (uint32_t i = 0; i < 40; ++i) {
    const bool pushed = queue.push({MidiClock, 0, i});
    assert(pushed == (i < MidiQueue::kSize));
  }
  for (uint32_t i = 0; i < MidiQueue::kSize; ++i) {
    MidiEvent event{};
    assert(queue.pop(event) && event.time == i && event.type == MidiClock);
  }
  MidiEvent none{};
  assert(!queue.pop(none));

  // Random push and pop across many wraps. Full pushes drop the newest.
  Rng rng{99};
  uint32_t pushed = 0, popped = 0;
  for (int op = 0; op < 1000000; ++op) {
    if (rng.below(2)) {
      const bool ok = queue.push({MidiPosition, 0, pushed});
      assert(ok == (pushed - popped < MidiQueue::kSize));
      if (ok) ++pushed;
    } else {
      MidiEvent event{};
      const bool ok = queue.pop(event);
      assert(ok == (pushed != popped));
      if (ok) {
        assert(event.time == popped);
        ++popped;
      }
    }
  }
  std::printf("MIDI queue: 32 deep, keeps order, drops the newest when full (%u events, 1000000 random ops)\n",
              popped);
}

void midi_queue_discard() {
  MidiQueue queue;
  for (uint32_t i = 0; i < 20; ++i) assert(queue.push({MidiClock, 0, i}));
  queue.discard();
  MidiEvent event{};
  assert(!queue.pop(event));
  assert(queue.push({MidiStart, 0, 99}));
  assert(queue.pop(event) && event.type == MidiStart && event.time == 99);
  std::puts("MIDI queue discard: drops everything queued, keeps later events");
}

void midi_sanitize() {
  Settings settings;
  settings.external = 9;
  Engine::sanitize(settings);
  assert(settings.external == Midi);
  settings.external = External;
  Engine::sanitize(settings);
  assert(settings.external == External);
}
} // namespace

int main() {
  internal_precision();
  external_lock();
  swing_preserves_downbeats();
  fastest_clock_and_trim();
  modulation();
  scope_capture();
  midi_lock(120);
  midi_lock(174);
  midi_stop_continue();
  midi_position_continue();
  midi_tempo_jump();
  midi_dropout();
  midi_stalled_bunch();
  midi_ppqn_load_keeps_lock();
  midi_bunched_pairs();
  midi_clock_without_start();
  midi_ignored_by_internal_and_external();
  midi_queue_order();
  midi_queue_discard();
  midi_sanitize();
}
