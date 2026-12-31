#ifndef GRID_MIDI_H_
#define GRID_MIDI_H_

#include <stdint.h>

namespace grid {

// Arduino-free so the host tests can use the same queue.
enum MidiType : uint8_t {
  MidiNone, MidiClock, MidiStart, MidiContinue, MidiStop, MidiPosition
};

struct MidiEvent {
  uint8_t type;
  uint16_t position; // sixteenths, MidiPosition only
  uint32_t time;     // cycle count when the USB poll read the event
};

// Single producer (USB poll) and single consumer (core ISR). A full queue
// drops the newest event, so the consumer never sees a gap in the order.
class MidiQueue {
public:
  static constexpr uint32_t kSize = 32;

  bool push(const MidiEvent& event) {
    const uint32_t head = head_;
    if (head - tail_ >= kSize) return false;
    slots_[head & (kSize - 1)] = event;
    barrier();
    head_ = head + 1;
    return true;
  }

  bool pop(MidiEvent& event) {
    const uint32_t tail = tail_;
    if (tail == head_) return false;
    barrier();
    event = slots_[tail & (kSize - 1)];
    barrier();
    tail_ = tail + 1;
    return true;
  }

  // Consumer side only: drops everything queued so far.
  void discard() {
    MidiEvent event{};
    while (pop(event)) {
    }
  }

private:
  // Same barrier as publish() in APP_GRID.h. The host build only needs the
  // compiler fence.
  static void barrier() {
#ifdef __arm__
    asm volatile("dmb" ::: "memory");
#else
    asm volatile("" ::: "memory");
#endif
  }

  volatile uint32_t head_ = 0;
  volatile uint32_t tail_ = 0;
  MidiEvent slots_[kSize] = {};
};

} // namespace grid
#endif
