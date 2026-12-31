#ifndef GRID_HARDWARE_H_
#define GRID_HARDWARE_H_

#include <Arduino.h>
#include "grid/Midi.h"

namespace grid {

#ifdef UOC_SIMULATOR
extern volatile uint32_t simulated_cycles;
inline uint32_t cycles() { return simulated_cycles; }
#else
inline uint32_t cycles() { return ARM_DWT_CYCCNT; }
#endif

extern volatile uint32_t clock_edge;
extern volatile uint32_t worst_cycles;
extern volatile uint32_t longest_interval;
extern volatile uint32_t overruns;
extern MidiQueue midi_queue; // USB poll -> core ISR, defined in Main.cpp

} // namespace grid
#endif
