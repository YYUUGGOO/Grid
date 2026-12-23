#ifndef APP_GRID_H_
#define APP_GRID_H_

#include <Arduino.h>
#include "grid/Engine.h"
#include "grid/Hardware.h"
#include "grid/Scope.h"
#include "OC_ADC.h"
#include "OC_DAC.h"
#include "OC_apps.h"
#include "OC_digital_inputs.h"
#include "OC_ui.h"
#include "src/drivers/display.h"

#ifdef UOC_SIMULATOR
extern "C" [[gnu::used, gnu::noinline, gnu::noipa, gnu::externally_visible]]
void sim_grid_tick(grid::Engine* engine, const grid::Input* input, grid::Frame* output) {
  *output = engine->tick(*input);
}

extern "C" const uint32_t sim_grid_abi[] __attribute__((used, externally_visible)) = {
  sizeof(grid::Engine), alignof(grid::Engine), sizeof(grid::Input), sizeof(grid::Frame)
};
#endif

namespace GridApp {
using namespace grid;

Engine engine;
Settings controls;
Settings snapshots[2];
volatile uint8_t published = 0;
uint8_t applied = 0;
volatile uint8_t commands = 0;
volatile uint32_t readback = 0;
volatile uint8_t output_activity = 0;
int selected_lane = 0;
int row = 0;
int page = 0;
uint8_t mod_parameter = LevelMod;
bool saved = false;
volatile bool active = false;
bool save_requested = false;
Scope scope;
volatile bool scoping = false;
int scope_view = 0; // 0 shows all lanes, 1-4 a single one
int scope_time = 6;
constexpr int kScopePage = 5;
constexpr uint8_t kToggle = 1, kReset = 2, kStop = 4;
constexpr uint32_t kRunning = 1u << 16;
constexpr uint32_t kLocked = 1u << 17;

struct Parameter { const char* label; int low; int high; };
constexpr Parameter global[] = {
  {"BPM", 1000, 30000}, {"Source", 0, 1}, {"Clock PPQN", 0, 5},
  {"Trim ppm", -500, 500}, {"Seed", 1, 0x7fffffff}, {"ISR max us", 0, 0},
  {"Slot max us", 0, 0}, {"Overruns", 0, 0},
};
constexpr Parameter wave[] = {
  {"Rate", 0, kRatioCount - 1}, {"Shape", 0, ShapeCount - 1}, {"Width", 0, 100},
  {"Phase", 0, 99}, {"Level", 0, 100}, {"Offset", -100, 100},
  {"Slew", 0, 100}, {"Invert", 0, 1}, {"Mute", 0, 1}, {"One shot", 0, 1}
};
constexpr Parameter pattern[] = {
  {"Chance", 0, 100}, {"Steps", 0, 64}, {"Hits", 0, 64}, {"Rotate", 0, 64},
  {"Pad", 0, 64}, {"Loop", 0, 64}, {"Nap", 0, 64}, {"Wake", 0, 64},
  {"Loop shift", 0, 64}, {"Timing", 0, FlexCount - 1}, {"Amount", 0, 100},
  {"Ghost %", 0, 100}
};
constexpr Parameter patch[] = {
  {"Cross op", 0, CrossCount - 1}, {"Source", 0, 7}, {"Scale", 0, ScaleCount - 1},
  {"Root", 0, 11}, {"CV target", 1, ModCount - 1}, {"CV input", 0, 3},
  {"CV depth", -100, 100}, {"CV bias", -100, 100}
};

constexpr const char* shape_names[] = {
  "Pulse", "Tri", "Sine", "Rise", "Fall", "Exp", "Log", "Env",
  "Flat top", "Sm Pulse", "Step rnd", "Glide rnd", "Ratchet", "CV S&H"
};
constexpr const char* flex_names[] = {"Straight","Swing","Human","Accel","Decel","Hump","Bounce"};
constexpr const char* cross_names[] = {
  "Off","Mix","Mask","Mult","Min","Max","Add","Subtract","S&H","Latch","AND","OR","XOR"
};
constexpr const char* scale_names[] = {"Off","Chrom","Major","Minor","Major p","Minor p"};
constexpr const char* mod_names[] = {
  "Off","Level","Width","Phase","Chance","Offset","Rotate","Timing","Rate",
  "Steps","Hits","Pad","Slew","Root"
};
constexpr const char* notes[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
constexpr const char* sources[] = {"Out A","Out B","Out C","Out D","CV 1","CV 2","CV 3","CV 4"};

void publish() {
  const uint8_t inactive = 1 - published;
  snapshots[inactive] = controls;
  Engine::sanitize(snapshots[inactive]);
  asm volatile("dmb" ::: "memory");
  published = inactive;
}

void request(uint8_t command) {
  uint32_t primask;
  asm volatile("mrs %0, primask\n cpsid i" : "=r"(primask) :: "memory");
  commands |= command;
  asm volatile("msr primask, %0" :: "r"(primask) : "memory");
}

void configure_scope() {
  uint32_t primask;
  asm volatile("mrs %0, primask\n cpsid i" : "=r"(primask) :: "memory");
  scope.configure(scope_time, scope_view ? scope_view - 1 : selected_lane);
  asm volatile("msr primask, %0" :: "r"(primask) : "memory");
}

void open_page(int next) {
  page = next;
  row = 0;
  // The interrupt only spends time on capture while the page is open.
  scoping = false;
  if (page == kScopePage) {
    configure_scope();
    scoping = true;
  }
}

const Parameter* parameters(int& size) {
  switch (page) {
    case 1: size = ARRAY_SIZE(global); return global;
    case 2: size = ARRAY_SIZE(wave); return wave;
    case 3: size = ARRAY_SIZE(pattern); return pattern;
    default: size = ARRAY_SIZE(patch); return patch;
  }
}

uint8_t* field(int index) {
  auto& lane = controls.lanes[selected_lane];
  switch (page) {
    case 2: {
      uint8_t* fields[] = {&lane.ratio, &lane.shape, &lane.width, &lane.phase, &lane.level,
                           nullptr, &lane.slew, &lane.invert, &lane.mute, &lane.triggered};
      return fields[index];
    }
    case 3: {
      uint8_t* fields[] = {&lane.chance, &lane.steps, &lane.hits, &lane.shift, &lane.pad,
                           &lane.loop, &lane.nap, &lane.wake, &lane.loop_shift, &lane.flex,
                           &lane.flex_amount, &lane.ghost};
      return fields[index];
    }
    default: {
      uint8_t* fields[] = {&lane.cross, &lane.source, &lane.scale, &lane.root};
      return fields[index];
    }
  }
}

int value(int index) {
  const auto& lane = controls.lanes[selected_lane];
  if (page == 1) {
    switch (index) {
      case 0: return controls.tempo;
      case 1: return controls.external;
      case 2: return controls.ppqn;
      case 3: return controls.trim_ppm;
      case 4: return controls.seed & 0x7fffffff;
      case 5: return worst_cycles / (kCpuHz / 1000000);
      case 6: return longest_interval / (kCpuHz / 1000000);
      default: return overruns;
    }
  }
  if (page == 2 && index == 5) return lane.offset;
  if (page == 4 && index >= 4) {
    const auto& mapping = lane.modulation[mod_parameter - 1];
    if (index == 4) return mod_parameter;
    if (index == 5) return mapping.cv;
    if (index == 6) return mapping.depth;
    return mapping.bias;
  }
  return *field(index);
}

void set(int index, int next) {
  auto& lane = controls.lanes[selected_lane];
  if (page == 1) {
    switch (index) {
      case 0: controls.tempo = next; break;
      case 1: controls.external = next; break;
      case 2: controls.ppqn = next; break;
      case 3: controls.trim_ppm = next; break;
      case 4: controls.seed = next; break;
      default: return;
    }
  } else if (page == 2 && index == 5) {
    lane.offset = next;
  } else if (page == 4 && index >= 4) {
    auto& mapping = lane.modulation[mod_parameter - 1];
    switch (index) {
      case 4: mod_parameter = next; return;
      case 5: mapping.cv = next; break;
      case 6: mapping.depth = next; break;
      default: mapping.bias = next; break;
    }
  } else {
    *field(index) = next;
  }
  saved = false;
  publish();
}

void tempo_text(uint16_t tempo) {
  graphics.print(static_cast<int>(tempo / 100));
  graphics.print(".");
  if (tempo % 100 < 10) graphics.print("0");
  graphics.print(static_cast<int>(tempo % 100));
}

void print_value(int index) {
  const int v = value(index);
  if (page == 1) {
    if (index == 0) { tempo_text(v); return; }
    if (index == 1) { graphics.print(v ? "EXT" : "INT"); return; }
    if (index == 2) { graphics.print(ppqn_values[v]); return; }
  }
  if (page == 2) {
    if (index == 0) { graphics.print(ratio_names[v]); return; }
    if (index == 1) { graphics.print(shape_names[v]); return; }
  }
  if (page == 3 && index == 9) { graphics.print(flex_names[v]); return; }
  if (page == 4) {
    if (index == 0) { graphics.print(cross_names[v]); return; }
    if (index == 1) { graphics.print(sources[v]); return; }
    if (index == 2) { graphics.print(scale_names[v]); return; }
    if (index == 3) { graphics.print(notes[v]); return; }
    if (index == 4) { graphics.print(mod_names[v]); return; }
    if (index == 5) { graphics.print(v + 1); return; }
  }
  graphics.print(v);
}

void print_volts(int lane, bool fine) {
  const int hundredths = constrain(scope.pitch(lane), 0, kMaxOutputPitch) * 100 / kPitchPerVolt;
  graphics.print(hundredths / 100);
  graphics.print(".");
  graphics.print(hundredths / 10 % 10);
  if (fine) graphics.print(hundredths % 10);
}

void draw_trace(int lane, int first, int y, int height) {
  for (int i = first; i < kScopeColumns; ++i) {
    const auto column = scope.column(lane, i);
    const int top = (column.high * (height - 1) + 127) / 255;
    const int bottom = (column.low * (height - 1) + 127) / 255;
    graphics.drawVLine(27 + i, y + height - 1 - top, top - bottom + 1);
  }
}

void draw_scope(bool running) {
  graphics.print("Scope");
  graphics.setPrintPos(37, 1);
  graphics.print(scope_view ? sources[scope_view - 1] + 4 : "All");
  if (!running) {
    graphics.setPrintPos(62, 1);
    graphics.print("STOP");
  }
  graphics.setPrintPos(95, 1);
  graphics.print(timebases[scope_time].name);
  graphics.drawLine(1, 11, 126, 11);
  const int first = kScopeColumns - scope.prepare();
  if (!scope_view) {
    for (int i = 0; i < kLaneCount; ++i) {
      const int y = 13 + i * 13;
      graphics.setPrintPos(1, y + 2);
      graphics.print(sources[i] + 4);
      print_volts(i, false);
      draw_trace(i, first, y, 11);
    }
    return;
  }
  graphics.setPrintPos(1, 13);
  graphics.print("5V");
  graphics.setPrintPos(1, 34);
  print_volts(scope_view - 1, true);
  graphics.setPrintPos(1, 55);
  graphics.print("0V");
  for (int x = 27; x < 27 + kScopeColumns; x += 4) graphics.setPixel(x, 38);
  draw_trace(scope_view - 1, first, 13, 50);
}

void menu() {
  const uint32_t state = readback;
  graphics.setPrintPos(1, 1);
  if (page == kScopePage) {
    draw_scope(state & kRunning);
    return;
  }
  if (!page) {
    graphics.print("GRID");
    graphics.setPrintPos(39, 1);
    tempo_text(static_cast<uint16_t>(state));
    graphics.setPrintPos(89, 1);
    if (controls.external) graphics.print(state & kLocked ? "LOCK" : "EXT");
    else graphics.print(state & kRunning ? "RUN" : "STOP");
    graphics.drawLine(1, 11, 126, 11);
    for (int i = 0; i < kLaneCount; ++i) {
      const auto& lane = controls.lanes[i];
      const int y = 15 + i * 12;
      graphics.setPrintPos(6, y);
      graphics.print(sources[i] + 4);
      graphics.setPrintPos(17, y);
      graphics.print(ratio_names[lane.ratio]);
      graphics.setPrintPos(59, y);
      graphics.print(lane.mute ? "Mute" : shape_names[lane.shape]);
      if (output_activity & (1u << i)) graphics.drawRect(115, y, 7, 7);
      else graphics.drawFrame(115, y, 7, 7);
      if (i == selected_lane) graphics.invertRect(1, y - 1, 109, 10);
    }
    return;
  }
  constexpr const char* headings[] = {"", "Clock", "Wave", "Pattern", "Patch"};
  graphics.print(headings[page]);
  if (page > 1) {
    graphics.setPrintPos(103, 1);
    graphics.print(sources[selected_lane] + 4);
  } else if (saved) {
    graphics.setPrintPos(90, 1);
    graphics.print("Saved");
  } else if (save_requested) {
    graphics.setPrintPos(74, 1);
    graphics.print("Stop/save");
  }
  graphics.drawLine(1, 11, 126, 11);
  int size;
  const auto* params = parameters(size);
  const int first = constrain(row - 2, 0, size - 5);
  for (int i = first; i < first + 5; ++i) {
    const int y = 14 + (i - first) * 10;
    graphics.setPrintPos(3, y);
    graphics.print(params[i].label);
    graphics.setPrintPos(76, y);
    print_value(i);
    if (i == row) graphics.invertRect(1, y - 1, 125, 9);
  }
}
} // namespace GridApp

void Grid_init() { GridApp::publish(); }
constexpr size_t Grid_storageSize() { return 1 + sizeof(grid::Settings); }
size_t Grid_save(void* destination) {
  auto* bytes = static_cast<uint8_t*>(destination);
  bytes[0] = 2;
  memcpy(bytes + 1, &GridApp::controls, sizeof(grid::Settings));
  return Grid_storageSize();
}
size_t Grid_restore(const void* source) {
  const auto* bytes = static_cast<const uint8_t*>(source);
  using namespace GridApp;
  if (bytes[0] == 2) {
    Settings candidate;
    memcpy(&candidate, bytes + 1, sizeof candidate);
    bool valid = candidate.tempo >= 1000 && candidate.tempo <= 30000 && candidate.ppqn < kPpqnCount;
    for (const auto& lane : candidate.lanes) {
      valid &= lane.ratio < kRatioCount && lane.shape < ShapeCount && lane.flex < FlexCount &&
               lane.cross < CrossCount && lane.source < 8 && lane.scale < ScaleCount &&
               lane.root < 12;
    }
    if (valid) {
      Engine::sanitize(candidate);
      controls = candidate;
      publish();
    }
  }
  return Grid_storageSize();
}

void Grid_handleAppEvent(OC::AppEvent event) {
  using namespace GridApp;
  if (event == OC::APP_EVENT_SUSPEND) {
    request(kStop);
    active = false;
  } else if (event == OC::APP_EVENT_RESUME) {
    active = true;
  }
}

void Grid_loop() {
  using namespace GridApp;
  if (save_requested && !(readback & kRunning) && !OC::DigitalInputs::read_immediate(OC::DIGITAL_INPUT_3)) {
    OC::save_app_data();
    save_requested = false;
    saved = true;
  }
}

void Grid_menu() { GridApp::menu(); }
void Grid_screensaver() { GridApp::menu(); }
void Grid_handleButtonEvent(const UI::Event& event) {
  using namespace GridApp;
  using namespace OC;
  if (event.IsLongPress() && event.control == CONTROL_BUTTON_DOWN) {
    open_page(1);
    save_requested = true;
    return;
  }
  if (event.IsLongPress() && event.control == CONTROL_BUTTON_L) {
    open_page(kScopePage);
    return;
  }
  if (!event.IsRelease()) return;
  switch (event.control) {
    case CONTROL_BUTTON_UP:
      if (!save_requested || (readback & kRunning)) request(save_requested ? kStop : kToggle);
      break;
    case CONTROL_BUTTON_DOWN: request(kReset); break;
    case CONTROL_BUTTON_L:
      open_page(page ? 0 : 1);
      break;
    case CONTROL_BUTTON_R:
      open_page(page < 2 || page == kScopePage ? 2 : page + 1);
      break;
    default: break;
  }
}

void Grid_handleEncoderEvent(const UI::Event& event) {
  using namespace GridApp;
  if (!page) {
    if (event.control == OC::CONTROL_ENCODER_L) {
      selected_lane = constrain(selected_lane + event.value, 0, kLaneCount - 1);
    } else {
      controls.lanes[selected_lane].ratio = constrain(
          controls.lanes[selected_lane].ratio + event.value, 0, kRatioCount - 1);
      publish();
    }
    return;
  }
  if (page == kScopePage) {
    if (event.control == OC::CONTROL_ENCODER_L) {
      scope_view = constrain(scope_view + event.value, 0, kLaneCount);
      if (scope_view) selected_lane = scope_view - 1;
    } else {
      scope_time = constrain(scope_time + event.value, 0, kTimebaseCount - 1);
    }
    configure_scope();
    return;
  }
  int size;
  const auto* params = parameters(size);
  if (event.control == OC::CONTROL_ENCODER_L) {
    row = constrain(row + event.value, 0, size - 1);
  } else if (params[row].high > params[row].low) {
    const bool coarse_tempo = page == 1 && row == 0 && !(event.mask & OC::CONTROL_BUTTON_L);
    const int step = coarse_tempo ? 10 : 1;
    const auto next = static_cast<int64_t>(value(row)) + event.value * step;
    set(row, static_cast<int>(constrain(next, params[row].low, params[row].high)));
  }
}

void FASTRUN Grid_isr() {
  using namespace GridApp;
  using namespace OC;
  if (applied != published) {
    applied = published;
    engine.apply_validated(snapshots[applied]);
  }
  const uint8_t control = commands;
  if (control) {
    commands = 0;
    if (control & kStop) engine.stop();
    else if (control & kToggle) engine.toggle();
    if (control & kReset) engine.reset();
  }
  const Input input = {
    cycles(), clock_edge, bool(DigitalInputs::clocked<DIGITAL_INPUT_1>()),
    bool(DigitalInputs::clocked<DIGITAL_INPUT_2>()),
    active && DigitalInputs::read_immediate(DIGITAL_INPUT_3),
    DigitalInputs::read_immediate(DIGITAL_INPUT_4),
    {static_cast<int16_t>(OC::ADC::pitch_value(ADC_CHANNEL_1)),
     static_cast<int16_t>(OC::ADC::pitch_value(ADC_CHANNEL_2)),
     static_cast<int16_t>(OC::ADC::pitch_value(ADC_CHANNEL_3)),
     static_cast<int16_t>(OC::ADC::pitch_value(ADC_CHANNEL_4))}
  };
#ifdef UOC_SIMULATOR
  Frame frame;
  sim_grid_tick(&engine, &input, &frame);
#else
  const Frame frame = engine.tick(input);
#endif
  const DAC_CHANNEL channel[] = {DAC_CHANNEL_A, DAC_CHANNEL_B, DAC_CHANNEL_C, DAC_CHANNEL_D};
  uint8_t outputs = 0;
  for (int i = 0; i < kLaneCount; ++i) {
    DAC::set_pitch(channel[i], frame.pitch[i], 0);
    if (frame.pitch[i] > kPitchPerVolt / 2) outputs |= 1u << i;
  }
  output_activity = outputs;
  if (scoping) scope.sample(frame.pitch);
  readback = frame.tempo | (frame.running ? kRunning : 0) | (frame.locked ? kLocked : 0) |
             (uint32_t{frame.beat} << 18);
}
#endif
