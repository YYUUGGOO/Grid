// Copyright (c) 2015, 2016 Max Stadler, Patrick Dowling
//
// Original Author : Max Stadler
// Heavily modified: Patrick Dowling (pld@gurkenkiste.com)
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

// Main startup/loop for O&C firmware

#include <Arduino.h>
#include <EEPROM.h>
#include "SimBridge.h"
#ifdef GRID_FIRMWARE
#include "grid/Engine.h"
#include "grid/Hardware.h"
#include "grid/Midi.h"
#include "OC_config.h"
static_assert(OC_CORE_TIMER_RATE == grid::kFrameUs, "Grid PIT and engine timing must agree");
volatile uint32_t grid::worst_cycles = 0;
volatile uint32_t grid::longest_interval = 0;
volatile uint32_t grid::overruns = 0;
grid::MidiQueue grid::midi_queue;
#endif

#include "OC_core.h"
#include "OC_apps.h"
#include "OC_DAC.h"
#include "OC_debug.h"
#include "OC_gpio.h"
#include "OC_ADC.h"
#include "OC_calibration.h"
#include "OC_digital_inputs.h"
#include "OC_menus.h"
#include "OC_strings.h"
#include "OC_ui.h"
#include "OC_options.h"
#include "src/drivers/display.h"
#include "src/drivers/ADC/OC_util_ADC.h"
#include "util/util_debugpins.h"
#include "VBiasManager.h"
#include "HSMIDI.h"

unsigned long LAST_REDRAW_TIME = 0;
uint_fast8_t MENU_REDRAW = true;
OC::UiMode ui_mode = OC::UI_MODE_MENU;
const bool DUMMY = false;

/*  ------------------------ UI timer ISR ---------------------------   */

IntervalTimer UI_timer;

void FASTRUN UI_timer_ISR() {
  OC_DEBUG_PROFILE_SCOPE(OC::DEBUG::UI_cycles);
  OC::ui.Poll();
  OC_DEBUG_RESET_CYCLES(OC::ui.ticks(), 2048, OC::DEBUG::UI_cycles);
}

#if defined(GRID_FIRMWARE) && !defined(UOC_SIMULATOR)
/*  ------------------- MIDI poll (Grid only) ------------------------   */

// USB MIDI is read here and nowhere else in the Grid build. This timer runs at
// priority 112, the same as IRQ_USBOTG, so the poll and usb_isr never preempt
// each other and usb_isr can edit the rx queue without disabling interrupts.
// Reading from the 25 us core ISR (priority 16) would race usb_isr, and reading
// from loop() would add milliseconds of jitter.
IntervalTimer MIDI_poll_timer;

void FASTRUN MIDI_poll_ISR() {
  const uint32_t now = grid::cycles();
  for (int i = 0; i < 16; ++i) {
    // read() also returns 0 for messages it does not pass on, so only stop
    // once no packet bytes are left.
    if (!usbMIDI.read()) {
      // Not passed on: getType() still holds the previous message, so push nothing.
      if (!usb_midi_available()) break;
      continue;
    }
    grid::MidiEvent event{};
    event.time = now;
    switch (usbMIDI.getType()) {
      case 0xF8: event.type = grid::MidiClock; break;
      case 0xFA: event.type = grid::MidiStart; break;
      case 0xFB: event.type = grid::MidiContinue; break;
      case 0xFC: // Stop
      case 0xFF: // SystemReset counts as Stop
        event.type = grid::MidiStop; break;
      case 0xF2: // Song Position, in sixteenths
        event.type = grid::MidiPosition;
        event.position = (usbMIDI.getData1() & 0x7F) | ((usbMIDI.getData2() & 0x7F) << 7);
        break;
      default: continue;
    }
    grid::midi_queue.push(event); // full: the newest event is dropped
  }
}
#endif

/*  ------------------------ core timer ISR ---------------------------   */
IntervalTimer CORE_timer;
volatile bool OC::CORE::app_isr_enabled = false;
volatile bool OC::CORE::display_update_enabled = false;
volatile bool OC::CORE::app_loop_enabled = false;
volatile uint32_t OC::CORE::ticks = 0;

void FASTRUN CORE_timer_ISR() {
#ifdef GRID_FIRMWARE
  const auto entered = grid::cycles();
#ifndef UOC_SIMULATOR
  static uint32_t previous;
  const uint32_t interval = entered - previous;
  if (previous && interval > grid::longest_interval) grid::longest_interval = interval;
  if (previous && interval > grid::kFrameCycles * 3 / 2) ++grid::overruns;
  previous = entered;
#endif
  OC::DAC::GridCommit();
  OC::ADC::Scan_DMA();
  OC::DigitalInputs::Scan();
  ++OC::CORE::ticks;
  if (OC::CORE::app_isr_enabled) OC::apps::ISR();
  OC::DAC::GridStage();
#ifndef UOC_SIMULATOR
  if (OC::CORE::ticks % (1000 / grid::kFrameUs) == 0) UI_timer_ISR();
  // OLED SPI is synchronous and chunked. The DAC owns the slot start.
  // Leave 14 us for a chunk, its addressing, and any preemption.
  // A busy patch may never leave that much, so every 32nd slot sends one anyway.
  // That slot can push the next DAC update late by part of a chunk. Phase comes
  // from timestamps and does not drift. A full frame then takes about 51 ms.
  static uint8_t starved = 0;
  if (grid::cycles() - entered < grid::kFrameCycles - (grid::kCpuHz / 1000000) * 14 ||
      ++starved >= 32) {
    starved = 0;
    display::UpdateGrid();
  }
  const auto spent = grid::cycles() - entered;
  if (spent > grid::worst_cycles) grid::worst_cycles = spent;
#else
  (void)entered;
#endif
#else
  DEBUG_PIN_SCOPE(OC_GPIO_DEBUG_PIN2);
  OC_DEBUG_PROFILE_SCOPE(OC::DEBUG::ISR_cycles);

  // DAC and display share SPI. By first updating the DAC values, then starting
  // a DMA transfer to the display things are fairly nicely interleaved. In the
  // next ISR, the display transfer is finalized (CS update).

#ifndef UOC_SIMULATOR
  display::Flush();
  OC::DAC::Update();
  display::Update();
#else
  OC::DAC::Update();
#endif

  // see OC_ADC.h for details; empirically (with current parameters), Scan_DMA() picks up new samples @ 5.55kHz
  OC::ADC::Scan_DMA();

  // Pin changes are tracked in separate ISRs, so depending on prio it might
  // need extra precautions.
  OC::DigitalInputs::Scan();

#ifndef OC_UI_SEPARATE_ISR
  TODO needs a counter
  UI_timer_ISR();
#endif

  ++OC::CORE::ticks;
  if (OC::CORE::app_isr_enabled)
    OC::apps::ISR();

  OC_DEBUG_RESET_CYCLES(OC::CORE::ticks, 16384, OC::DEBUG::ISR_cycles);
#endif
}

/*       ---------------------------------------------------------         */

void setup() {
#ifdef UOC_SIMULATOR
  OC::calibration_load();
  OC::SetFlipMode(OC::calibration_data.flipcontrols());
  OC::ADC::Init(&OC::calibration_data.adc, OC::calibration_data.flipcontrols());
  OC::DAC::Init(&OC::calibration_data.dac, OC::calibration_data.flipcontrols());
  display::Init();
  OC::ui.Init();
  OC::ui.configure_encoders(OC::calibration_data.encoder_config());
  sim_begin();
  OC::apps::Init(false);
#else
  delay(50);
  Serial.begin(9600);

  NVIC_SET_PRIORITY(IRQ_PORTB, 0); // TR1 = 0 = PTB16
  SPI_init();
  SERIAL_PRINTLN("* O&C BOOTING...");
  SERIAL_PRINTLN("* %s", OC::Strings::VERSION);

  OC::DEBUG::Init();

  delay(400);

  OC::calibration_load();
  OC::SetFlipMode(OC::calibration_data.flipcontrols());

  OC::DigitalInputs::Init();

  OC::ADC::Init(&OC::calibration_data.adc, OC::calibration_data.flipcontrols());
  OC::ADC::Init_DMA();
  OC::DAC::Init(&OC::calibration_data.dac, OC::calibration_data.flipcontrols());

#ifdef GRID_FIRMWARE
  OC::DAC::set_all_octave(0);
  OC::DAC::Update();
  ARM_DEMCR |= ARM_DEMCR_TRCENA;
  ARM_DWT_CTRL |= ARM_DWT_CTRL_CYCCNTENA;
#endif
  display::AdjustOffset(OC::calibration_data.display_offset);
  display::SetFlipMode( OC::calibration_data.flipscreen() );
  display::Init();

  GRAPHICS_BEGIN_FRAME(true);
  GRAPHICS_END_FRAME();

  OC::ui.Init();
  OC::ui.configure_encoders(OC::calibration_data.encoder_config());

  SERIAL_PRINTLN("* CORE ISR @%luus", OC_CORE_TIMER_RATE);
  CORE_timer.begin(CORE_timer_ISR, OC_CORE_TIMER_RATE);
#ifdef GRID_FIRMWARE
  CORE_timer.priority(16);
#else
  CORE_timer.priority(OC_CORE_TIMER_PRIO);
#endif

#if defined(OC_UI_SEPARATE_ISR) && !defined(GRID_FIRMWARE)
  SERIAL_PRINTLN("* UI ISR @%luus", OC_UI_TIMER_RATE);
  UI_timer.begin(UI_timer_ISR, OC_UI_TIMER_RATE);
  UI_timer.priority(OC_UI_TIMER_PRIO);
#endif

  // first sign of life
  GRAPHICS_BEGIN_FRAME(true);
  graphics.setPrintPos(1, 28);
  graphics.print("*Main Screen Turn On*");
  GRAPHICS_END_FRAME();

  // Display splash screen and optional calibration
  bool reset_settings = false;
  ui_mode = OC::ui.Splashscreen(reset_settings);

  bool start_cal = false;
  if (ui_mode == OC::UI_MODE_CALIBRATE) {
    start_cal = true;
    ui_mode = OC::UI_MODE_MENU;
  }
  OC::ui.set_screensaver_timeout(OC::calibration_data.screensaver_timeout);

#ifdef VOR
  VBiasManager *vbias_m = vbias_m->get();
  vbias_m->SetState(VBiasManager::BI);
#endif

  // initialize apps
  OC::apps::Init(reset_settings);

  if (start_cal)
    OC::start_calibration();

#if defined(GRID_FIRMWARE) && !defined(UOC_SIMULATOR)
  // Start last, so no event is queued before the Grid app can consume it.
  MIDI_poll_timer.begin(MIDI_poll_ISR, 250);
  MIDI_poll_timer.priority(112);
#endif

  SERIAL_PRINTLN("[End of setup()]");
#endif
}

/*  ---------    main loop  --------  */

void FASTRUN loop() {

  OC::CORE::app_isr_enabled = true;
  OC::CORE::display_update_enabled = true;
  OC::CORE::app_loop_enabled = true;
  uint32_t menu_redraws = 0;
  while (true) {
#ifdef UOC_SIMULATOR
    if (!sim_service()) continue;
#endif

    // Refresh display
    if (MENU_REDRAW && OC::CORE::display_update_enabled
#if defined(UOC_SIMULATOR) || defined(GRID_FIRMWARE)
        && millis() - LAST_REDRAW_TIME >= 16
#endif
    ) {
      GRAPHICS_BEGIN_FRAME(false); // Don't busy wait

        if (OC::UI_MODE_APP_SETTINGS == ui_mode) {
          // Only draw the App menu here...
          // Handle events and process state changes elsewhere.
          OC::ui.AppSettings(true);

        } else if (OC::UI_MODE_MENU == ui_mode) {
          OC_DEBUG_RESET_CYCLES(menu_redraws, 512, OC::DEBUG::MENU_draw_cycles);
          OC_DEBUG_PROFILE_SCOPE(OC::DEBUG::MENU_draw_cycles);
          OC::apps::current_app->DrawMenu();
          ++menu_redraws;

          #ifdef VOR
          // JEJ:On app screens, show the bias popup, if necessary
          VBiasManager *vbias_m = vbias_m->get();
          vbias_m->DrawPopupPerhaps();
          #endif

        } else {
          OC::apps::current_app->DrawScreensaver();
        }
        MENU_REDRAW = 0;
        LAST_REDRAW_TIME = millis();
      GRAPHICS_END_FRAME();
    }

    // Run current app
    if (OC::CORE::app_loop_enabled)
      OC::apps::current_app->loop();

    // Take care of queued tasks
    OC::CORE::FlushTasks();

    // UI events
    if (OC::UI_MODE_APP_SETTINGS == ui_mode) {
      if (!OC::ui.AppSettings(false)) {
        // exit menu, resume app
        ui_mode = OC::UI_MODE_MENU;
      }
    } else {
      OC::UiMode mode = OC::ui.DispatchEvents(OC::apps::current_app);

      // State transition for app
      if (mode != ui_mode) {
        if (OC::UI_MODE_SCREENSAVER == mode)
          OC::apps::current_app->HandleAppEvent(OC::APP_EVENT_SCREENSAVER_ON);
        else if (OC::UI_MODE_SCREENSAVER == ui_mode)
          OC::apps::current_app->HandleAppEvent(OC::APP_EVENT_SCREENSAVER_OFF);
        else if (OC::UI_MODE_APP_SETTINGS == mode)
          OC::apps::current_app->HandleAppEvent(OC::APP_EVENT_SUSPEND);

        ui_mode = mode;
      }
    }

    if (millis() - LAST_REDRAW_TIME > REDRAW_TIMEOUT_MS)
      MENU_REDRAW = 1;

#ifdef MTP_INTERFACE
    // handle MTP Disk requests
    MTP.loop();
#endif

#ifndef UOC_SIMULATOR
    static size_t cap_idx = 0;
    static elapsedMicros cap_send_time = 0;
    // check for request from PC to capture the screen
    if (Serial && Serial.available() > 0) {
      bool capreq = false;
      do {
        int cmd = Serial.read();
        switch (cmd) {
#ifdef PRINT_DEBUG
          case 'z':
            Serial.println("-=[ PEW PEW NERDS! ]=-");
            Serial.println("Secret Menu Options:");
            Serial.printf("'I' = Toggle App ISR [%s]\n", OC::CORE::app_isr_enabled ? "ON" : "OFF");
            Serial.printf("'D' = Toggle Display Redraw [%s]\n", OC::CORE::display_update_enabled ? "ON" : "OFF");
            Serial.printf("'L' = Toggle App Loop [%s]\n", OC::CORE::app_loop_enabled ? "ON" : "OFF");
            break;

          case 'I':
            OC::CORE::app_isr_enabled = !OC::CORE::app_isr_enabled;
            Serial.printf("App ISR = %s\n", OC::CORE::app_isr_enabled ? "ON" : "OFF");
            break;
          case 'D':
            OC::CORE::display_update_enabled = !OC::CORE::display_update_enabled;
            Serial.printf("Display Redraw = %s\n", OC::CORE::display_update_enabled ? "ON" : "OFF");
            break;
          case 'L':
            OC::CORE::app_loop_enabled = !OC::CORE::app_loop_enabled;
            Serial.printf("App Loop = %s\n", OC::CORE::app_loop_enabled ? "ON" : "OFF");
            break;

            // TODO:
          case '+':
          case '-':
            // simulate UP and DOWN buttons
            break;
          case '[':
          case ']':
            // simulate Encoder button press
            break;
          case ',':
          case '.':
            // simulate Left Encoder turn
            break;
          case '<':
          case '>':
            // simulate Right Encoder turn
            break;
#endif
          default:
            capreq = true;
            break;
        }
      } while (Serial.available() > 0);
      if (capreq) {
        display::frame_buffer.capture_request();
        cap_idx = 0;
      }
    }

    // check for frame buffer to have capture data ready
    const uint8_t *capture_data = display::frame_buffer.captured();
    if (capture_data && cap_send_time > 950) {
      cap_send_time = 0;
      capture_data += cap_idx; // start where we left off

      // limit to n bytes every 950 micros
      const size_t chunk_size = 32;
      for (size_t i=0; i < chunk_size; i++) {
        uint8_t n = *capture_data++;
        if (n < 16) Serial.print("0");
        Serial.print(n, HEX);

        if (++cap_idx >= display::frame_buffer.kFrameSize) {
          // we're done sending this one
          Serial.println();
          Serial.flush();
          cap_idx = 0;
          display::frame_buffer.capture_retire();
          break;
        }
      }
    }
#endif

  }
}


