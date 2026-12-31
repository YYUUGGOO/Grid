#ifndef GRID_ENGINE_H_
#define GRID_ENGINE_H_

#include <stdint.h>

namespace grid {

constexpr uint32_t kCpuHz = 120000000;
constexpr uint32_t kFrameUs = 25;
constexpr uint32_t kFrameCycles = kCpuHz / 1000000 * kFrameUs;
constexpr uint16_t kFull = 65535;
constexpr int kPitchPerVolt = 1536;
constexpr int kMaxOutputPitch = 5 * kPitchPerVolt;
constexpr int kLaneCount = 4;
constexpr int kRatioCount = 33;
constexpr int kUnityRatio = 16;
constexpr int kPpqnCount = 6;

extern const uint8_t ppqn_values[kPpqnCount];
extern const char* const ratio_names[kRatioCount];

enum Shape : uint8_t {
  Pulse, Triangle, Sine, Rising, Falling, Exponential, Logarithmic,
  Envelope, FlatTop, SmoothPulse, Steps, Glide, Ratchet, CVTrack, ShapeCount
};
enum Flex : uint8_t { Straight, Swing, Human, Faster, Slower, Hump, Bounce, FlexCount };
enum Cross : uint8_t { Solo, Mix, Mask, Multiply, Minimum, Maximum,
                       Add, Subtract, SampleHold, Latch, And, Or, Xor, CrossCount };
enum Scale : uint8_t { Free, Chromatic, Major, Minor, Pentatonic, MinorPentatonic, ScaleCount };
enum Mod : uint8_t { NoMod, LevelMod, WidthMod, PhaseMod, ChanceMod, OffsetMod,
                     ShiftMod, FlexMod, RateMod, EuclidStepsMod, HitsMod, PadMod, SlewMod, RootMod, ModCount };

// Settings.external: where the clock comes from.
enum Source : uint8_t { Internal, External, Midi };

struct Mapping {
  uint8_t cv = 0;
  int8_t depth = 0;
  int8_t bias = 0;
};

struct Lane {
  uint8_t ratio = kUnityRatio;
  uint8_t shape = Pulse;
  uint8_t width = 50;
  uint8_t phase = 0;
  uint8_t level = 100;
  int8_t offset = 0;
  uint8_t slew = 0;
  uint8_t chance = 100;
  uint8_t steps = 0;
  uint8_t hits = 0;
  uint8_t shift = 0;
  uint8_t ghost = 0;
  uint8_t pad = 0;
  uint8_t loop = 0;
  uint8_t nap = 0;
  uint8_t wake = 0;
  uint8_t loop_shift = 0;
  uint8_t flex = Straight;
  uint8_t flex_amount = 0;
  uint8_t cross = Solo;
  uint8_t source = 0;
  uint8_t scale = Free;
  uint8_t root = 0;
  Mapping modulation[ModCount - 1];
  uint8_t triggered = 0;
  uint8_t invert = 0;
  uint8_t mute = 0;
};

struct Settings {
  uint16_t tempo = 12000; // hundredths of BPM
  int16_t trim_ppm = 0;
  uint8_t external = Internal; // Source. MIDI is always 24 PPQN; ppqn is for External
  uint8_t ppqn = 0;
  uint32_t seed = 0x81d32f65;
  Lane lanes[kLaneCount];
};
static_assert(sizeof(Settings) == 272, "Grid EEPROM layout changed");

struct Input {
  uint32_t now;
  uint32_t clock_edge;
  bool clocked;
  bool reset;
  bool run_gate;
  bool fill;
  int16_t cv[kLaneCount]; // O_C pitch units, 1536 per volt
  uint8_t midi = 0;       // MidiType, at most one per tick
  uint16_t position = 0;  // sixteenths, for MidiPosition
  uint32_t midi_time = 0; // cycle count of the USB poll that read the event
};

struct Frame {
  int16_t pitch[kLaneCount];
  uint8_t beat;
  bool running;
  bool locked;
  uint16_t tempo;
};

// Fixed-point clock and modulation engine. Calls and settings changes belong
// to one timing thread. The engine is shared by the ARM and host timing tests.
class Engine {
public:
  Engine();
  static void sanitize(Settings& settings);
  void apply(const Settings& settings);
  void apply_validated(const Settings& settings);
  void toggle() { panel_run_ = !panel_run_; }
  void stop() { panel_run_ = false; }
  void reset() { reset_requested_ = true; }
  Frame tick(const Input& input);

private:
  struct Voice {
    uint64_t phase = 0;
    uint64_t rate = 0;
    uint32_t cycle = 0;
    uint32_t render_cycle = 0;
    uint32_t pattern_cycle = UINT32_MAX;
    uint16_t sample = 0;
    uint16_t raw = 0;
    uint16_t held = 0;
    uint16_t smoothed = 0;
    bool allowed = true;
    bool sampled_high = false;
    bool complete = false;
    uint8_t ratio = kUnityRatio;
  };

  void reset_phase(const Input& input);
  void set_rate(uint64_t rate);
  void set_lane_rate(int lane);
  uint8_t clock_ppqn() const;
  void follow(const Input& input);
  void follow_midi(const Input& input);
  void midi_transport(uint8_t type, uint16_t position);
  void set_locked_rate(uint64_t base, int64_t error, uint32_t interval);
  void update_lane(int index, uint32_t elapsed, const Input& input);
  uint32_t ordinal(int lane) const;
  uint16_t render(int lane, uint16_t phase, const Input& input) const;

  Settings settings_;
  Voice voices_[kLaneCount];
  uint32_t previous_ = 0;
  uint32_t last_edge_ = 0;
  uint32_t interval_ = 0;
  uint32_t beats_ = 0;
  uint64_t master_phase_ = 0;
  uint64_t master_rate_ = 0;
  uint8_t pulse_ = 0;
  bool initialized_ = false;
  bool seen_edge_ = false;
  bool locked_ = false;
  bool panel_run_ = false;
  bool running_ = false;
  bool reset_requested_ = false;
  bool previous_fill_ = false;

  // MIDI clock. Times are kept relative to last_edge_ so the 32-bit cycle
  // counter can wrap freely.
  int64_t midi_period_ = 0;   // Q8 cycles per clock
  int64_t midi_filtered_ = 0; // Q8: filtered time of the last clock minus last_edge_
  uint16_t midi_position_ = 0;
  uint8_t midi_wait_ = 0;     // clocks to skip after Continue with a position
  uint8_t midi_count_ = 0;    // clocks since (re)lock, selects the gains
  uint8_t midi_pulses_ = 1;   // clocks sharing the last timestamp, before a period is known
  bool midi_known_ = false;   // a period has been measured since the source changed
  bool midi_armed_ = false;   // the next clock is the downbeat
  bool midi_resume_ = false;  // Continue without a position: run, do not reset
  bool midi_started_ = false;
  bool midi_position_known_ = false;
  bool midi_outlier_ = false;
  bool resuming_ = false;     // this tick must not restart the lanes
};

} // namespace grid
#endif
