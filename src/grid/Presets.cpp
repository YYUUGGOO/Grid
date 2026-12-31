// Arduino-free: built by the firmware and by tests/grid_presets.cpp.
#include "Presets.h"
#include <string.h>

namespace grid {
namespace {
int64_t clamp64(int64_t v, int64_t lo, int64_t hi) {
  return v < lo ? lo : v > hi ? hi : v;
}

// Writes LSB-first. Capacity is the worst case, so the encoder cannot run out.
class Encoder {
public:
  static constexpr bool kDecoding = false;
  Encoder(uint8_t* out, size_t capacity) : out_(out), capacity_(capacity) {
    memset(out_, 0, capacity_);
  }
  bool bit(bool& b) { return put(b ? 1 : 0, 1); }
  bool number(int64_t& v, int64_t lo, int64_t hi) {
    return put(static_cast<uint32_t>(v - lo), bits_for_range(static_cast<uint64_t>(hi - lo)));
  }
  size_t bytes() const { return (pos_ + 7) / 8; }

private:
  bool put(uint32_t value, unsigned bits) {
    for (unsigned i = 0; i < bits; ++i, ++pos_) {
      if (pos_ >= capacity_ * 8) return false;
      if ((value >> i) & 1) out_[pos_ >> 3] |= uint8_t(1u << (pos_ & 7));
    }
    return true;
  }
  uint8_t* out_;
  size_t capacity_;
  size_t pos_ = 0;
};

// Every read is bounds-checked against length, so corrupt input cannot
// read past the end of the buffer.
class Decoder {
public:
  static constexpr bool kDecoding = true;
  Decoder(const uint8_t* in, size_t length) : in_(in), length_(length) {}
  bool bit(bool& b) {
    uint32_t v;
    if (!get(v, 1)) return false;
    b = v != 0;
    return true;
  }
  bool number(int64_t& v, int64_t lo, int64_t hi) {
    uint32_t raw;
    if (!get(raw, bits_for_range(static_cast<uint64_t>(hi - lo)))) return false;
    if (raw > static_cast<uint64_t>(hi - lo)) return false;
    v = lo + raw;
    return true;
  }
  // All bytes used, and the padding bits in the last byte are zero.
  bool finished() const {
    if ((pos_ + 7) / 8 != length_) return false;
    for (size_t p = pos_; p < length_ * 8; ++p)
      if ((in_[p >> 3] >> (p & 7)) & 1) return false;
    return true;
  }

private:
  bool get(uint32_t& value, unsigned bits) {
    value = 0;
    for (unsigned i = 0; i < bits; ++i, ++pos_) {
      if (pos_ >= length_ * 8) return false;
      value |= uint32_t((in_[pos_ >> 3] >> (pos_ & 7)) & 1) << i;
    }
    return true;
  }
  const uint8_t* in_;
  size_t length_;
  size_t pos_ = 0;
};

// Field-level coding shared by both directions. Each field has a flag bit
// and is only stored when it differs from the default.
template <typename Io, typename T>
bool value(Io& io, T& x, int64_t lo, int64_t hi) {
  int64_t v = clamp64(static_cast<int64_t>(x), lo, hi);
  if (!io.number(v, lo, hi)) return false;
  x = static_cast<T>(v);
  return true;
}

template <typename Io, typename T>
bool field(Io& io, T& x, T def, int64_t lo, int64_t hi) {
  bool on = clamp64(static_cast<int64_t>(x), lo, hi) != static_cast<int64_t>(def);
  if (!io.bit(on)) return false;
  if (!on) {
    if (Io::kDecoding) x = def;
    return true;
  }
  return value(io, x, lo, hi);
}

template <typename Io>
bool mapping(Io& io, Mapping& m, const Mapping& def) {
  bool on = clamp64(m.cv, 0, 3) != def.cv || clamp64(m.depth, -100, 100) != def.depth ||
            clamp64(m.bias, -100, 100) != def.bias;
  if (!io.bit(on)) return false;
  if (!on) {
    if (Io::kDecoding) m = def;
    return true;
  }
  return value(io, m.cv, 0, 3) && value(io, m.depth, -100, 100) && value(io, m.bias, -100, 100);
}

template <typename Io>
bool visit(Io& io, Settings& s) {
  const Settings d;
#define GRID_GLOBAL(name, lo, hi) if (!field(io, s.name, d.name, lo, hi)) return false;
  GRID_GLOBAL_FIELDS(GRID_GLOBAL)
#undef GRID_GLOBAL
  for (int i = 0; i < kLaneCount; ++i) {
    Lane& lane = s.lanes[i];
    const Lane& def = d.lanes[i];
#define GRID_LANE(name, lo, hi) if (!field(io, lane.name, def.name, lo, hi)) return false;
    GRID_LANE_FIELDS(GRID_LANE)
    for (int m = 0; m < ModCount - 1; ++m)
      if (!mapping(io, lane.modulation[m], def.modulation[m])) return false;
    GRID_LANE_SWITCHES(GRID_LANE)
#undef GRID_LANE
  }
  return true;
}

// The name is 8 six-bit codes, LSB-first, in the first kNameBytes bytes.
uint8_t name_code(char c) {
  if (c >= 'a' && c <= 'z') c = char(c - 32);
  for (unsigned i = 0; i < kNameCodes; ++i)
    if (kNameChars[i] == c) return uint8_t(i);
  return 0;
}

void put_name(uint8_t* out, const char* name) {
  memset(out, 0, kNameBytes);
  bool ended = false;
  for (int i = 0; i < kNameLength; ++i) {
    // Stop at the terminator, so short names are space padded.
    const char c = ended ? ' ' : name[i];
    ended = ended || c == 0;
    const uint8_t code = name_code(ended ? ' ' : c);
    for (int b = 0; b < 6; ++b) {
      const unsigned pos = unsigned(i * 6 + b);
      if ((code >> b) & 1) out[pos >> 3] |= uint8_t(1u << (pos & 7));
    }
  }
}

uint8_t get_code(const uint8_t* blob, int i) {
  uint8_t code = 0;
  for (int b = 0; b < 6; ++b) {
    const unsigned pos = unsigned(i * 6 + b);
    code |= uint8_t(((blob[pos >> 3] >> (pos & 7)) & 1) << b);
  }
  return code;
}
} // namespace

size_t pack_settings(const Settings& settings, uint8_t* out) {
  Settings copy = settings;
  Encoder io(out, kMaxPacked);
  // Cannot fail: the buffer is the worst case for any Settings.
  if (!visit(io, copy)) return 0;
  return io.bytes();
}

bool unpack_settings(const uint8_t* in, size_t length, Settings& out) {
  if (!length || length > kMaxPacked) return false;
  Decoder io(in, length);
  Settings s;
  if (!visit(io, s) || !io.finished()) return false;
  Engine::sanitize(s);
  out = s;
  return true;
}

bool import_legacy(const uint8_t* bytes, Settings& out) {
  // v0.1.0 wrote the Settings struct verbatim; Engine.h asserts its size.
  Settings s;
  memcpy(&s, bytes, sizeof s);
  bool valid = s.tempo >= 1000 && s.tempo <= 30000 && s.ppqn < kPpqnCount;
  for (const auto& lane : s.lanes) {
    valid &= lane.ratio < kRatioCount && lane.shape < ShapeCount && lane.flex < FlexCount &&
             lane.cross < CrossCount && lane.source < 8 && lane.scale < ScaleCount &&
             lane.root < 12;
  }
  if (!valid) return false;
  Engine::sanitize(s);
  out = s;
  return true;
}

void PresetStore::clear() {
  memset(data_, 0, sizeof data_);
  data_[0] = kPresetVersion;
  set_live(Settings{});
}

void PresetStore::set_live(const Settings& settings) {
  uint8_t packed[kMaxPacked];
  const size_t length = pack_settings(settings, packed);
  data_[1] = uint8_t(length);
  memcpy(data_ + kLiveOffset, packed, length);
  memset(data_ + kLiveOffset + length, 0, kMaxPacked - length);
}

bool PresetStore::live(Settings& settings) const {
  return unpack_settings(data_ + kLiveOffset, data_[1], settings);
}

size_t PresetStore::slot_offset(int slot) const {
  size_t offset = kSlotsOffset;
  for (int i = 0; i < slot; ++i) offset += slot_length(i);
  return offset;
}

size_t PresetStore::used_bytes() const {
  size_t total = 0;
  for (int i = 0; i < kSlotCount; ++i) total += slot_length(i);
  return total;
}

bool PresetStore::used(int slot) const {
  return slot >= 0 && slot < kSlotCount && slot_length(slot) != 0;
}

bool PresetStore::save(int slot, const char* name, const Settings& settings) {
  if (slot < 0 || slot >= kSlotCount) return false;
  uint8_t blob[kMaxSlotBlob];
  const size_t packed = pack_settings(settings, blob + kNameBytes);
  put_name(blob, name);
  const size_t length = kNameBytes + packed;
  const size_t old = slot_length(slot);
  const size_t total = used_bytes();
  // Replacing a slot frees its old bytes before the new blob needs room.
  if (total - old + length > kSlotArea) return false;

  const size_t at = slot_offset(slot);
  const size_t end = kSlotsOffset + total;
  memmove(data_ + at + length, data_ + at + old, end - (at + old));
  memcpy(data_ + at, blob, length);
  const size_t new_end = end - old + length;
  if (new_end < end) memset(data_ + new_end, 0, end - new_end);
  data_[kLengthsOffset + slot] = uint8_t(length);
  return true;
}

bool PresetStore::load(int slot, Settings& settings) const {
  if (!used(slot)) return false;
  return unpack_settings(data_ + slot_offset(slot) + kNameBytes,
                         slot_length(slot) - kNameBytes, settings);
}

bool PresetStore::rename(int slot, const char* name) {
  if (!used(slot)) return false;
  put_name(data_ + slot_offset(slot), name);
  return true;
}

void PresetStore::erase(int slot) {
  if (!used(slot)) return;
  const size_t old = slot_length(slot);
  const size_t at = slot_offset(slot);
  const size_t end = kSlotsOffset + used_bytes();
  memmove(data_ + at, data_ + at + old, end - (at + old));
  memset(data_ + end - old, 0, old);
  data_[kLengthsOffset + slot] = 0;
}

void PresetStore::name(int slot, char out[kNameLength + 1]) const {
  if (!used(slot)) {
    out[0] = 0;
    return;
  }
  const uint8_t* blob = data_ + slot_offset(slot);
  int n = kNameLength;
  for (int i = 0; i < kNameLength; ++i) {
    const uint8_t code = get_code(blob, i);
    out[i] = code < kNameCodes ? kNameChars[code] : ' ';
  }
  while (n > 0 && out[n - 1] == ' ') --n;
  if (n == 0) {
    // A blank name would look empty, so a used slot shows its default "SLOT n".
    memcpy(out, "SLOT ", 5);
    out[5] = char('1' + slot);
    out[6] = 0;
    return;
  }
  out[n] = 0;
}

size_t PresetStore::free_bytes() const { return kSlotArea - used_bytes(); }

int PresetStore::percent_used() const {
  return static_cast<int>(used_bytes() * 100 / kSlotArea);
}

bool PresetStore::valid_slot(int slot) const {
  const size_t length = slot_length(slot);
  if (length <= kNameBytes) return false;
  const uint8_t* blob = data_ + slot_offset(slot);
  for (int i = 0; i < kNameLength; ++i)
    if (get_code(blob, i) >= kNameCodes) return false;
  Settings settings;
  return unpack_settings(blob + kNameBytes, length - kNameBytes, settings);
}

bool PresetStore::load_image(const uint8_t* bytes) {
  if (bytes[0] != kPresetVersion) return false;
  memcpy(data_, bytes, kPresetImageSize);

  // A bad live setup falls back to defaults. set_live also re-zeroes the
  // padding, so the image is canonical again.
  Settings live_settings;
  if (!live(live_settings)) live_settings = Settings{};
  set_live(live_settings);

  // A directory that cannot describe a valid layout drops every slot.
  size_t total = 0;
  bool directory_ok = true;
  for (int i = 0; i < kSlotCount; ++i) {
    if (slot_length(i) > kMaxSlotBlob) directory_ok = false;
    total += slot_length(i);
  }
  if (total > kSlotArea) directory_ok = false;
  if (!directory_ok) {
    memset(data_ + kLengthsOffset, 0, kSlotCount);
    memset(data_ + kSlotsOffset, 0, kSlotArea);
    return true;
  }

  for (int i = 0; i < kSlotCount; ++i) {
    if (slot_length(i) && !valid_slot(i)) erase(i);
  }
  const size_t end = kSlotsOffset + used_bytes();
  memset(data_ + end, 0, kPresetImageSize - end);
  return true;
}

} // namespace grid
