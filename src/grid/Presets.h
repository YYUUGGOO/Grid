#ifndef GRID_PRESETS_H_
#define GRID_PRESETS_H_

#include <stddef.h>
#include <stdint.h>
#include "Engine.h"

namespace grid {

// Preset slots are stored as one fixed-size EEPROM payload. The layout is:
//   [0]                version (kPresetVersion)
//   [1]                length of the live setup
//   [2, 2+kMaxPacked)  live setup, zero padded so saving it cannot fail
//   [.. +8)            length of each slot blob (0 = empty)
//   [..]               slot blobs back to back in slot order, zero padded
// A slot blob is 6 bytes of packed name followed by the packed Settings.
constexpr uint8_t kPresetVersion = 3;
constexpr uint8_t kLegacyVersion = 2; // v0.1.0: version byte + raw Settings
constexpr size_t kPresetImageSize = 986; // derived in APP_GRID.h, asserted there
constexpr int kSlotCount = 8;
constexpr int kNameLength = 8;
constexpr size_t kNameBytes = 6;
// Characters a name may use: the subset the 6x8 font draws. Index = 6-bit code.
constexpr char kNameChars[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.+#/:&!";
constexpr unsigned kNameCodes = sizeof(kNameChars) - 1;

// Shared field table. Each entry is (name, low, high): the value is stored
// as an offset from low in just enough bits for the range. A flag bit in
// front of each field says whether it differs from the default Settings{}.
#define GRID_GLOBAL_FIELDS(X) \
  X(tempo, 1000, 30000) X(trim_ppm, -500, 500) X(external, 0, 2) \
  X(ppqn, 0, kPpqnCount - 1) X(seed, 0, 0xffffffffu)
#define GRID_LANE_FIELDS(X) \
  X(ratio, 0, kRatioCount - 1) X(shape, 0, ShapeCount - 1) X(width, 0, 100) \
  X(phase, 0, 99) X(level, 0, 100) X(offset, -100, 100) X(slew, 0, 100) \
  X(chance, 0, 100) X(steps, 0, 64) X(hits, 0, 64) X(shift, 0, 64) \
  X(ghost, 0, 100) X(pad, 0, 64) X(loop, 0, 64) X(nap, 0, 64) X(wake, 0, 64) \
  X(loop_shift, 0, 64) X(flex, 0, FlexCount - 1) X(flex_amount, 0, 100) \
  X(cross, 0, CrossCount - 1) X(source, 0, 7) X(scale, 0, ScaleCount - 1) \
  X(root, 0, 11)
#define GRID_LANE_SWITCHES(X) X(triggered, 0, 1) X(invert, 0, 1) X(mute, 0, 1)

constexpr unsigned bits_for_range(uint64_t range) {
  unsigned bits = 0;
  for (; range; range >>= 1) ++bits;
  return bits;
}

// Worst case: every field and mapping differs from its default.
constexpr unsigned worst_case_bits() {
  unsigned global = 0;
#define GRID_GLOBAL_BITS(name, lo, hi) + 1 + bits_for_range(uint64_t(int64_t(hi) - int64_t(lo)))
  global = 0 GRID_GLOBAL_FIELDS(GRID_GLOBAL_BITS);
#undef GRID_GLOBAL_BITS
  unsigned lane = 0;
#define GRID_LANE_BITS(name, lo, hi) + 1 + bits_for_range(uint64_t(int64_t(hi) - int64_t(lo)))
  lane = 0 GRID_LANE_FIELDS(GRID_LANE_BITS) GRID_LANE_SWITCHES(GRID_LANE_BITS);
#undef GRID_LANE_BITS
  // Mapping: flag, cv (0..3), depth and bias (-100..100).
  lane += (ModCount - 1) * (1 + 2 + 8 + 8);
  return global + kLaneCount * lane;
}
constexpr size_t kMaxPacked = (worst_case_bits() + 7) / 8;
constexpr size_t kMaxSlotBlob = kNameBytes + kMaxPacked;

static_assert(kMaxPacked <= 255, "slot lengths are stored in one byte");

// Packs settings into out (at least kMaxPacked bytes). Returns the length.
size_t pack_settings(const Settings& settings, uint8_t* out);
// Fully checked decode. Leaves out untouched on failure.
bool unpack_settings(const uint8_t* in, size_t length, Settings& out);
// Validates a v0.1.0 Settings struct (272 bytes, after the version byte).
bool import_legacy(const uint8_t* bytes, Settings& out);

class PresetStore {
public:
  PresetStore() { clear(); }

  void clear();                     // defaults, all slots empty
  void set_live(const Settings& settings);
  bool live(Settings& settings) const;
  bool save(int slot, const char* name, const Settings& settings); // false if full
  bool load(int slot, Settings& settings) const;
  bool rename(int slot, const char* name);
  void erase(int slot);
  void name(int slot, char out[kNameLength + 1]) const;
  bool used(int slot) const;
  size_t free_bytes() const;
  int percent_used() const;

  // Returns false (and changes nothing) if the version is unknown. Otherwise
  // the image is copied in and every part is checked: a bad live setup
  // becomes the default, a bad slot directory drops all slots, and a corrupt
  // slot is erased.
  bool load_image(const uint8_t* bytes);
  const uint8_t* image() const { return data_; }
  static constexpr size_t size() { return kPresetImageSize; }

private:
  static constexpr size_t kLiveOffset = 2;
  static constexpr size_t kLengthsOffset = kLiveOffset + kMaxPacked;
  static constexpr size_t kSlotsOffset = kLengthsOffset + kSlotCount;
  static constexpr size_t kSlotArea = kPresetImageSize - kSlotsOffset;

  size_t slot_length(int slot) const { return data_[kLengthsOffset + slot]; }
  size_t slot_offset(int slot) const;
  size_t used_bytes() const;
  bool valid_slot(int slot) const;

  uint8_t data_[kPresetImageSize];
};

} // namespace grid
#endif // GRID_PRESETS_H_
