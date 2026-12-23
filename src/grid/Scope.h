#ifndef GRID_SCOPE_H_
#define GRID_SCOPE_H_

#include "Engine.h"

namespace grid {

struct Timebase { const char* name; uint32_t ticks; bool roll; };
constexpr int kScopeColumns = 100;
// ticks = window / 100 columns / 25 us
constexpr Timebase timebases[] = {
  {"25ms", 10, false}, {"50ms", 20, false}, {"100ms", 40, false},
  {"250ms", 100, false}, {"500ms", 200, false}, {"1s", 400, true},
  {"2s", 800, true}, {"5s", 2000, true}, {"10s", 4000, true},
  {"30s", 12000, true}, {"60s", 24000, true}, {"5min", 120000, true},
};
constexpr int kTimebaseCount = sizeof(timebases) / sizeof(timebases[0]);
static_assert(kFrameUs == 25, "Scope timebases assume 25 us frames");

// Min/max capture of the values sent to the DAC. Every frame lands in a
// column, so pulses narrower than a pixel stay visible. Short windows capture
// triggered sweeps into a back buffer and wait for the UI to take them. Long
// windows roll through a ring.
class Scope {
public:
  struct Column { uint8_t low, high; };

  // Call with the sampling interrupt masked.
  void configure(int timebase, int trigger_lane) {
    ticks_ = timebases[timebase].ticks;
    roll_ = timebases[timebase].roll;
    trigger_ = trigger_lane;
    level_ = kMaxOutputPitch / 2;
    armed_ = !roll_;
    seeded_ = ready_ = false;
    waited_ = elapsed_ = 0;
    head_ = filled_ = 0;
    front_ = origin_ = shown_ = 0;
  }

  // Timer interrupt, once per frame.
  inline __attribute__((always_inline)) void sample(const int16_t* pitch) {
    if (!seeded_) {
      for (int i = 0; i < kLaneCount; ++i) last_[i] = pitch[i];
      restart_column();
      seeded_ = true;
    }
    if (armed_ && !ready_) {
      const bool rising = last_[trigger_] < level_ && pitch[trigger_] >= level_;
      if (rising || ++waited_ >= kAutoTrigger) {
        armed_ = false;
        waited_ = elapsed_ = 0;
        head_ = 0;
        sweep_low_ = sweep_high_ = pitch[trigger_];
        restart_column();  // Starts at the previous value to draw the edge
      }
    }
    for (int i = 0; i < kLaneCount; ++i) last_[i] = pitch[i];
    if (armed_ || ready_) return;

    for (int i = 0; i < kLaneCount; ++i) {
      if (pitch[i] < low_[i]) low_[i] = pitch[i];
      if (pitch[i] > high_[i]) high_[i] = pitch[i];
    }
    if (++elapsed_ < ticks_) return;
    elapsed_ = 0;
    auto& buffer = columns_[roll_ ? 0 : 1 - front_];
    for (int i = 0; i < kLaneCount; ++i) buffer[i][head_] = {scale(low_[i]), scale(high_[i])};
    if (low_[trigger_] < sweep_low_) sweep_low_ = low_[trigger_];
    if (high_[trigger_] > sweep_high_) sweep_high_ = high_[trigger_];
    restart_column();
    const bool wrapped = head_ + 1 == kScopeColumns;
    head_ = wrapped ? 0 : head_ + 1;
    if (roll_) {
      if (filled_ < kScopeColumns) filled_ = filled_ + 1;
    } else if (wrapped) {
      if (sweep_high_ > sweep_low_) level_ = (sweep_low_ + sweep_high_ + 1) / 2;
      armed_ = true;
      ready_ = true;
    }
  }

  // UI thread, once before reading columns. Returns how many are valid. They
  // are right-aligned, so the newest is always kScopeColumns - 1.
  int prepare() {
    if (roll_) {
      const int filled = filled_;
      origin_ = head_;
      return shown_ = filled;
    }
    if (ready_) {
      front_ = 1 - front_;
      shown_ = kScopeColumns;
      ready_ = false;  // Hands the old front buffer back to the interrupt
    }
    return shown_;
  }

  Column column(int lane, int index) const {
    if (!roll_) return columns_[front_][lane][index];
    return columns_[0][lane][(origin_ + index) % kScopeColumns];
  }

  int pitch(int lane) const { return last_[lane]; }

private:
  static constexpr uint32_t kAutoTrigger = 1000000 / kFrameUs;

  static uint8_t scale(int pitch) {
    return pitch <= 0 ? 0 : pitch >= kMaxOutputPitch ? 255 : (pitch * 17) >> 9;
  }
  inline __attribute__((always_inline)) void restart_column() {
    for (int i = 0; i < kLaneCount; ++i) low_[i] = high_[i] = last_[i];
  }

  Column columns_[2][kLaneCount][kScopeColumns] = {};
  volatile int16_t last_[kLaneCount] = {};
  int16_t low_[kLaneCount] = {};
  int16_t high_[kLaneCount] = {};
  int16_t level_ = kMaxOutputPitch / 2;
  int16_t sweep_low_ = 0;
  int16_t sweep_high_ = 0;
  uint32_t ticks_ = 800;
  uint32_t elapsed_ = 0;
  uint32_t waited_ = 0;
  volatile uint8_t head_ = 0;
  volatile uint8_t filled_ = 0;
  volatile uint8_t front_ = 0;
  volatile bool ready_ = false;
  bool roll_ = true;
  bool armed_ = false;
  bool seeded_ = false;
  uint8_t trigger_ = 0;
  uint8_t origin_ = 0;
  uint8_t shown_ = 0;
};

} // namespace grid
#endif
