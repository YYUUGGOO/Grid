#pragma once

#include <Arduino.h>

#ifdef UOC_SIMULATOR

extern "C" {
extern volatile int32_t sim_cv[4];  // Firmware pitch units, 1536 per volt
extern volatile uint32_t sim_gpio;  // 1 = pin high
extern volatile uint32_t sim_until; // Slice end in virtual milliseconds
extern uint8_t sim_oled[1024];     // Eight SSD1306/SH1106 pages
}

bool sim_service();
void sim_begin();
void sim_present(const uint8_t* frame);

inline bool oc_read_pin(uint8_t pin) {
  return pin >= 32 || (sim_gpio & (1u << pin));
}
#else
inline bool oc_read_pin(uint8_t pin) { return digitalReadFast(pin); }
#endif
