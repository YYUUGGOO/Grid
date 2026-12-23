#include "grid/Engine.h"
#include "grid/Scope.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>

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
} // namespace

int main() {
  internal_precision();
  external_lock();
  swing_preserves_downbeats();
  fastest_clock_and_trim();
  modulation();
  scope_capture();
}
