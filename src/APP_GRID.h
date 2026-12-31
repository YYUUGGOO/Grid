#ifndef APP_GRID_H_
#define APP_GRID_H_

#include <Arduino.h>
#include "grid/Engine.h"
#include "grid/Presets.h"
#include "grid/Hardware.h"
#include "grid/Scope.h"
#include "OC_ADC.h"
#include "OC_DAC.h"
#include "OC_apps.h"
#include "OC_config.h"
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
// Snapshot generations. The newest snapshot is snapshots[published & 1]. Each
// publish bumps the generation, so several publishes before the ISR runs (boot
// publishes the defaults, then the restore publishes the saved setup) still apply
// the newest one. A toggle would cancel out and leave the engine on the defaults.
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
// Set on resume. The core ISR, the only MIDI consumer, drops what queued while
// another app ran, so stale clocks do not replay.
volatile bool midi_discard = false;
bool save_requested = false;
Scope scope;
volatile bool scoping = false;
int scope_view = 0; // 0 shows all lanes, 1-4 a single one
int scope_time = 6;
constexpr int kScopePage = 5;
constexpr uint8_t kToggle = 1, kReset = 2, kStop = 4;
constexpr uint32_t kRunning = 1u << 16;
constexpr uint32_t kLocked = 1u << 17;
// Presets page (6), opened by holding Up. Only the main thread touches the store.
constexpr int kPresetPage = 6;
constexpr int kActionLoad = 0, kActionSave = 1, kActionRename = 2, kActionClear = 3;
constexpr const char* preset_actions[] = {"Load", "Save", "Rename", "Clear"};
constexpr uint32_t kFullNoticeMs = 1500;
PresetStore presets;
int preset_slot = 0;
int preset_action = kActionLoad;
bool preset_sure = false;     // second press needed for Save over a used slot, Clear
bool preset_renaming = false;
int preset_cursor = 0;
char preset_name[kNameLength + 1] = {};
uint32_t preset_full_until = 0;

struct Parameter { const char* label; int low; int high; };
constexpr Parameter global[] = {
  {"BPM", 1000, 30000}, {"Source", 0, Midi}, {"Clock PPQN", 0, 5},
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
constexpr const char* clock_sources[] = {"INT", "EXT", "MIDI"};

void publish() {
  const uint8_t next = published + 1;
  snapshots[next & 1] = controls;
  Engine::sanitize(snapshots[next & 1]);
  asm volatile("dmb" ::: "memory");
  published = next;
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
  preset_sure = false;
  preset_renaming = false;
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
    if (index == 1) { graphics.print(clock_sources[v]); return; }
    if (index == 2) { graphics.print(controls.external == Midi ? 24 : ppqn_values[v]); return; }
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

void preset_changed() {
  // The EEPROM write waits for a stopped transport, like the Hold Down save.
  saved = false;
  save_requested = true;
}

void preset_load(int slot) {
  Settings next;
  if (!presets.load(slot, next)) return;
  // Trim calibrates this module's oscillator, not the song, so it survives a load.
  next.trim_ppm = controls.trim_ppm;
  controls = next;
  saved = false;
  publish();
}

void preset_save(int slot) {
  char name[kNameLength + 1];
  if (presets.used(slot)) {
    presets.name(slot, name); // overwriting keeps the name
  } else {
    memcpy(name, "SLOT ", 5);
    name[5] = char('1' + slot);
    name[6] = 0;
  }
  if (presets.save(slot, name, controls)) preset_changed();
  else preset_full_until = millis() + kFullNoticeMs;
}

void preset_rename_begin(int slot) {
  presets.name(slot, preset_name);
  for (int i = strlen(preset_name); i < kNameLength; ++i) preset_name[i] = ' ';
  preset_name[kNameLength] = 0;
  preset_cursor = 0;
  preset_renaming = true;
}

void preset_rename_turn(int delta) {
  int code = 0;
  for (int i = 0; i < int(kNameCodes); ++i)
    if (kNameChars[i] == preset_name[preset_cursor]) code = i;
  const int count = int(kNameCodes);
  code = ((code + delta) % count + count) % count;
  preset_name[preset_cursor] = kNameChars[code];
}

void preset_press() {
  if (preset_renaming) {
    presets.rename(preset_slot, preset_name);
    preset_renaming = false;
    preset_changed();
    return;
  }
  const bool used = presets.used(preset_slot);
  const int action = used ? preset_action : kActionSave; // an empty slot only offers Save
  // Overwriting and clearing need a second press.
  const bool confirm = action == kActionClear || (action == kActionSave && used);
  if (confirm && !preset_sure) {
    preset_sure = true;
    return;
  }
  preset_sure = false;
  switch (action) {
    case kActionLoad: preset_load(preset_slot); break;
    case kActionSave:
      preset_save(preset_slot);
      preset_action = kActionLoad;
      break;
    case kActionRename: preset_rename_begin(preset_slot); break;
    default:
      presets.erase(preset_slot);
      preset_changed();
      preset_action = kActionLoad;
      break;
  }
}

void preset_turn(const UI::Event& event) {
  preset_sure = false; // any turn cancels a pending overwrite or clear
  if (preset_renaming) {
    if (event.control == OC::CONTROL_ENCODER_L)
      preset_cursor = constrain(preset_cursor + event.value, 0, kNameLength - 1);
    else
      preset_rename_turn(event.value);
  } else if (event.control == OC::CONTROL_ENCODER_L) {
    const int slot = constrain(preset_slot + event.value, 0, kSlotCount - 1);
    if (slot != preset_slot) {
      preset_slot = slot;
      preset_action = kActionLoad;
    }
  } else if (presets.used(preset_slot)) {
    preset_action = constrain(preset_action + event.value, kActionLoad, kActionClear);
  }
}

void draw_presets() {
  graphics.print("Presets");
  graphics.setPrintPos(46, 1);
  graphics.print(presets.percent_used());
  graphics.print("%");
  if (millis() < preset_full_until) {
    graphics.setPrintPos(90, 1);
    graphics.print("Full");
  } else if (save_requested) {
    graphics.setPrintPos(74, 1);
    graphics.print("Stop/save");
  } else if (saved) {
    graphics.setPrintPos(90, 1);
    graphics.print("Saved");
  }
  graphics.drawLine(1, 11, 126, 11);
  const int first = constrain(preset_slot - 2, 0, kSlotCount - 5);
  for (int i = first; i < first + 5; ++i) {
    const int y = 14 + (i - first) * 10;
    const bool selected = i == preset_slot;
    char name[kNameLength + 1];
    presets.name(i, name);
    graphics.setPrintPos(3, y);
    graphics.print(i + 1);
    graphics.setPrintPos(14, y);
    if (selected && preset_renaming) {
      // The row stays plain so the cursor cell is the only inverted part.
      graphics.print(preset_name);
      graphics.invertRect(14 + preset_cursor * 6, y - 1, 6, 9);
      continue;
    }
    graphics.print(name[0] ? name : "--");
    if (selected) {
      graphics.setPrintPos(76, y);
      graphics.print(preset_sure ? "Sure?" : preset_actions[presets.used(i) ? preset_action : kActionSave]);
      graphics.invertRect(1, y - 1, 125, 9);
    }
  }
}

// Values start at x=76. Seed and Overruns can run to ten digits, which would be
// cut off at the right edge, so those rows are right-aligned instead.
int value_x(int index) {
  if (page == 1 && (index == 4 || index == 7)) {
    int digits = 1;
    for (uint32_t v = static_cast<uint32_t>(value(index)); v >= 10; v /= 10) ++digits;
    return 128 - 6 * digits;
  }
  return 76;
}

void menu() {
  const uint32_t state = readback;
  graphics.setPrintPos(1, 1);
  if (page == kScopePage) {
    draw_scope(state & kRunning);
    return;
  }
  if (page == kPresetPage) {
    draw_presets();
    return;
  }
  if (!page) {
    graphics.print("GRID");
    graphics.setPrintPos(39, 1);
    tempo_text(static_cast<uint16_t>(state));
    graphics.setPrintPos(89, 1);
    if (controls.external) graphics.print(state & kLocked ? "LOCK" : controls.external == Midi ? "MIDI" : "EXT");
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
    graphics.setPrintPos(value_x(i), y);
    print_value(i);
    if (i == row) graphics.invertRect(1, y - 1, 125, 9);
  }
}
} // namespace GridApp

void Grid_init() { GridApp::publish(); }
// The image is the largest that fits the app data area. Grid and the Setup app
// take 4 header bytes each, and the total is 2-byte aligned, so 10 bytes are
// spare; OC_apps.cpp asserts the final total.
static_assert(grid::kPresetImageSize == EEPROM_APPDATA_BINARY_SIZE - 10,
              "Grid image must fill the app data area");
constexpr size_t Grid_storageSize() { return grid::kPresetImageSize; }
// v0.1.0 wrote 273 bytes, padded to the 2-byte chunk alignment.
constexpr size_t kGridLegacyPayload = 274;

// Restore gets only the payload, so the caller passes the chunk's payload length
// and this checks it against the version byte.
bool Grid_acceptsChunk(const void* payload, size_t length) {
  if (!length) return false;
  const uint8_t version = static_cast<const uint8_t*>(payload)[0];
  if (version == grid::kPresetVersion) return length == Grid_storageSize();
  if (version == grid::kLegacyVersion) return length == kGridLegacyPayload;
  return false;
}

size_t Grid_save(void* destination) {
  using namespace GridApp;
  presets.set_live(controls);
  memcpy(destination, presets.image(), Grid_storageSize());
  return Grid_storageSize();
}

size_t Grid_restore(const void* source) {
  using namespace GridApp;
  const auto* bytes = static_cast<const uint8_t*>(source);
  if (bytes[0] == grid::kPresetVersion) {
    presets.load_image(bytes);
  } else if (bytes[0] == grid::kLegacyVersion) {
    Settings legacy;
    presets.clear();
    if (import_legacy(bytes + 1, legacy)) presets.set_live(legacy);
  } else {
    return Grid_storageSize();
  }
  Settings live;
  if (presets.live(live)) {
    controls = live;
    publish();
  }
  return Grid_storageSize();
}

void Grid_handleAppEvent(OC::AppEvent event) {
  using namespace GridApp;
  if (event == OC::APP_EVENT_SUSPEND) {
    request(kStop);
    active = false;
    OC::ui._preemptScreensaver(false);
  } else if (event == OC::APP_EVENT_RESUME) {
    active = true;
    midi_discard = true;
    // Long Up opens Presets, so it must not start the screensaver.
    OC::ui._preemptScreensaver(true);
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
  if (event.IsLongPress() && event.control == CONTROL_BUTTON_UP) {
    // Releasing a long press is LONG_RELEASE, which never reaches the Up case below,
    // so it does not toggle the transport.
    open_page(kPresetPage);
    return;
  }
  if (!event.IsRelease()) return;
  switch (event.control) {
    case CONTROL_BUTTON_UP:
      if (!save_requested || (readback & kRunning)) request(save_requested ? kStop : kToggle);
      break;
    case CONTROL_BUTTON_DOWN: request(kReset); break;
    case CONTROL_BUTTON_L:
      if (page == kPresetPage && preset_renaming) preset_renaming = false;
      else open_page(page ? 0 : 1);
      break;
    case CONTROL_BUTTON_R:
      if (page == kPresetPage) preset_press();
      else open_page(page < 2 || page >= kScopePage ? 2 : page + 1);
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
      saved = false;
      publish();
    }
    return;
  }
  if (page == kPresetPage) {
    preset_turn(event);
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
    engine.apply_validated(snapshots[applied & 1]);
  }
  const uint8_t control = commands;
  if (control) {
    commands = 0;
    if (control & kStop) engine.stop();
    else if (control & kToggle) engine.toggle();
    if (control & kReset) engine.reset();
  }
  Input input = {
    cycles(), clock_edge, bool(DigitalInputs::clocked<DIGITAL_INPUT_1>()),
    bool(DigitalInputs::clocked<DIGITAL_INPUT_2>()),
    active && DigitalInputs::read_immediate(DIGITAL_INPUT_3),
    DigitalInputs::read_immediate(DIGITAL_INPUT_4),
    {static_cast<int16_t>(OC::ADC::pitch_value(ADC_CHANNEL_1)),
     static_cast<int16_t>(OC::ADC::pitch_value(ADC_CHANNEL_2)),
     static_cast<int16_t>(OC::ADC::pitch_value(ADC_CHANNEL_3)),
     static_cast<int16_t>(OC::ADC::pitch_value(ADC_CHANNEL_4))}
  };
  // One event per slot. Events are dropped unless MIDI is the clock source,
  // so nothing stale replays after a change of source.
  if (midi_discard) {
    midi_discard = false;
    midi_queue.discard();
  }
  MidiEvent midi{};
  if (midi_queue.pop(midi) && snapshots[applied & 1].external == Midi) {
    input.midi = midi.type;
    input.position = midi.position;
    input.midi_time = midi.time;
  }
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
