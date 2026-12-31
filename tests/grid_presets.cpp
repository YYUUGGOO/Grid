#include "grid/Presets.h"
#include "grid/Engine.h"

// The font is the one the firmware prints with; PROGMEM is a no-op on the host.
#define PROGMEM
#include "extern/gfx_font_6x8.h"

#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

using namespace grid;

// Always on, unlike assert, so checks with side effects survive NDEBUG.
#define CHECK(expr)                                                              \
  do {                                                                           \
    if (!(expr)) {                                                               \
      std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #expr); \
      std::abort();                                                              \
    }                                                                            \
  } while (0)

namespace {
struct Rng {
  uint64_t state;
  uint64_t next() { // splitmix64
    uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  int64_t range(int64_t lo, int64_t hi) {
    return lo + int64_t(next() % (uint64_t(hi - lo) + 1));
  }
  bool chance(unsigned percent) { return next() % 100 < percent; }
};

template <typename T>
T pick(Rng& r, T def, int64_t lo, int64_t hi, unsigned percent) {
  return r.chance(percent) ? static_cast<T>(r.range(lo, hi)) : def;
}

// Random valid setup: each field is changed with the given probability.
Settings random_settings(Rng& r, unsigned percent) {
  const Settings d;
  Settings s;
#define RAND_GLOBAL(name, lo, hi) s.name = pick(r, d.name, lo, hi, percent);
  GRID_GLOBAL_FIELDS(RAND_GLOBAL)
#undef RAND_GLOBAL
  for (int i = 0; i < kLaneCount; ++i) {
    Lane& lane = s.lanes[i];
    const Lane& def = d.lanes[i];
#define RAND_LANE(name, lo, hi) lane.name = pick(r, def.name, lo, hi, percent);
    GRID_LANE_FIELDS(RAND_LANE)
    GRID_LANE_SWITCHES(RAND_LANE)
#undef RAND_LANE
    for (int m = 0; m < ModCount - 1; ++m) {
      if (r.chance(percent)) {
        lane.modulation[m].cv = uint8_t(r.range(0, 3));
        lane.modulation[m].depth = int8_t(r.range(-100, 100));
        lane.modulation[m].bias = int8_t(r.range(-100, 100));
      }
    }
  }
  return s;
}

// Every field differs from the default, so this is the largest encoding.
Settings worst_settings() {
  const Settings d;
  Settings s;
  auto other = [](auto def, int64_t lo, int64_t hi) {
    return static_cast<decltype(def)>(int64_t(def) == hi ? lo : hi);
  };
#define WORST_GLOBAL(name, lo, hi) s.name = other(d.name, lo, hi);
  GRID_GLOBAL_FIELDS(WORST_GLOBAL)
#undef WORST_GLOBAL
  for (int i = 0; i < kLaneCount; ++i) {
    Lane& lane = s.lanes[i];
    const Lane& def = d.lanes[i];
#define WORST_LANE(name, lo, hi) lane.name = other(def.name, lo, hi);
    GRID_LANE_FIELDS(WORST_LANE)
    GRID_LANE_SWITCHES(WORST_LANE)
#undef WORST_LANE
    for (auto& m : lane.modulation) m = Mapping{3, 100, -100};
  }
  return s;
}

// A plausible song: 8 changed fields per lane and one modulation each.
Settings typical_settings(Rng& r) {
  Settings s;
  s.tempo = uint16_t(r.range(4000, 20000));
  for (auto& lane : s.lanes) {
    lane.ratio = uint8_t(r.range(0, kRatioCount - 1));
    lane.shape = uint8_t(r.range(0, ShapeCount - 1));
    lane.width = uint8_t(r.range(0, 100));
    lane.phase = uint8_t(r.range(0, 99));
    lane.level = uint8_t(r.range(0, 100));
    lane.slew = uint8_t(r.range(0, 100));
    lane.steps = uint8_t(r.range(1, 16));
    lane.hits = uint8_t(r.range(0, 8));
    lane.modulation[0] = Mapping{1, 50, 0};
  }
  return s;
}

bool same(const Settings& a, const Settings& b) {
  bool eq = true;
#define EQ_GLOBAL(name, lo, hi) eq = eq && a.name == b.name;
  GRID_GLOBAL_FIELDS(EQ_GLOBAL)
#undef EQ_GLOBAL
  for (int i = 0; i < kLaneCount; ++i) {
    const Lane& x = a.lanes[i];
    const Lane& y = b.lanes[i];
#define EQ_LANE(name, lo, hi) eq = eq && x.name == y.name;
    GRID_LANE_FIELDS(EQ_LANE)
    GRID_LANE_SWITCHES(EQ_LANE)
#undef EQ_LANE
    for (int m = 0; m < ModCount - 1; ++m) {
      const Mapping& p = x.modulation[m];
      const Mapping& q = y.modulation[m];
      eq = eq && p.cv == q.cv && p.depth == q.depth && p.bias == q.bias;
    }
  }
  return eq;
}

bool in_range(const Settings& s) {
  bool ok = true;
#define RANGE_GLOBAL(name, lo, hi) \
  ok = ok && int64_t(s.name) >= int64_t(lo) && int64_t(s.name) <= int64_t(hi);
  GRID_GLOBAL_FIELDS(RANGE_GLOBAL)
#undef RANGE_GLOBAL
  for (int i = 0; i < kLaneCount; ++i) {
    const Lane& lane = s.lanes[i];
#define RANGE_LANE(name, lo, hi) \
  ok = ok && int64_t(lane.name) >= int64_t(lo) && int64_t(lane.name) <= int64_t(hi);
    GRID_LANE_FIELDS(RANGE_LANE)
    GRID_LANE_SWITCHES(RANGE_LANE)
#undef RANGE_LANE
    for (const auto& m : lane.modulation) {
      ok = ok && m.cv <= 3 && m.depth >= -100 && m.depth <= 100 && m.bias >= -100 && m.bias <= 100;
    }
  }
  return ok;
}

void check_round_trip(const Settings& s) {
  uint8_t buf[kMaxPacked];
  const size_t length = pack_settings(s, buf);
  CHECK(length >= 1 && length <= kMaxPacked);
  Settings out;
  CHECK(unpack_settings(buf, length, out));
  CHECK(same(out, s));
}

// The name fits 8 six-bit codes; these are the characters the font draws.
constexpr char kNameAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.+#/:&!";

void random_name(Rng& r, char out[kNameLength + 1]) {
  const int n = int(r.range(1, kNameLength));
  for (int i = 0; i < n; ++i) out[i] = kNameAlphabet[r.next() % (sizeof(kNameAlphabet) - 1)];
  out[n] = 0;
}

// Expected layout size: 6 name bytes plus the packed settings.
size_t blob_size(const Settings& s) {
  uint8_t buf[kMaxPacked];
  return kNameBytes + pack_settings(s, buf);
}

void size_report(const char* label, size_t value) {
  std::printf("  %-22s %3zu bytes\n", label, value);
}

void test_round_trips() {
  check_round_trip(Settings{});
  Rng r{0x1234567u};
  for (int i = 0; i < 20000; ++i) {
    const unsigned percent = i % 3 == 0 ? 10 : i % 3 == 1 ? 50 : 100;
    check_round_trip(random_settings(r, percent));
  }
  std::printf("Round trip: defaults and 20000 random valid setups\n");
}

void test_extremes() {
  size_t count = 0;
#define EXTREME_GLOBAL(name, lo, hi) \
  for (int64_t v : {int64_t(lo), int64_t(hi)}) { \
    Settings s; s.name = static_cast<decltype(s.name)>(v); check_round_trip(s); ++count; }
  GRID_GLOBAL_FIELDS(EXTREME_GLOBAL)
#undef EXTREME_GLOBAL
  for (int lane = 0; lane < kLaneCount; ++lane) {
#define EXTREME_LANE(name, lo, hi) \
    for (int64_t v : {int64_t(lo), int64_t(hi)}) { \
      Settings s; s.lanes[lane].name = static_cast<decltype(s.lanes[lane].name)>(v); \
      check_round_trip(s); ++count; }
    GRID_LANE_FIELDS(EXTREME_LANE)
    GRID_LANE_SWITCHES(EXTREME_LANE)
#undef EXTREME_LANE
    const Mapping extremes[] = {{3, 0, 0}, {0, -100, 0}, {0, 100, 0}, {0, 0, -100}, {0, 0, 100}};
    for (int m = 0; m < ModCount - 1; ++m) {
      for (const Mapping& extreme : extremes) {
        Settings s;
        s.lanes[lane].modulation[m] = extreme;
        check_round_trip(s);
        ++count;
      }
    }
  }
  std::printf("Min/max: %zu single-field extreme setups round trip\n", count);
}

void test_worst_case_size() {
  const Settings worst = worst_settings();
  uint8_t buf[kMaxPacked];
  CHECK(pack_settings(worst, buf) == kMaxPacked);
  CHECK(kMaxPacked <= 255);
  check_round_trip(worst);
  std::printf("Worst case: %zu bytes == kMaxPacked (%u bits)\n", kMaxPacked, worst_case_bits());
}

void test_store_basics() {
  PresetStore store;
  const size_t area = store.free_bytes();
  Rng r{77};
  for (int slot = 0; slot < kSlotCount; ++slot) {
    const Settings s = typical_settings(r);
    CHECK(!store.used(slot));
    CHECK(store.save(slot, "SLOT", s));
    CHECK(store.used(slot));
    Settings out;
    CHECK(store.load(slot, out) && same(out, s));
  }
  char name[kNameLength + 1];
  store.name(3, name);
  CHECK(std::strcmp(name, "SLOT") == 0);
  CHECK(store.rename(3, "RENAMED!"));
  store.name(3, name);
  CHECK(std::strcmp(name, "RENAMED!") == 0);
  store.erase(3);
  Settings gone;
  CHECK(!store.used(3) && !store.load(3, gone));
  store.name(3, name);
  CHECK(name[0] == 0);
  CHECK(!store.rename(3, "X"));
  store.erase(0);
  CHECK(!store.used(0));
  CHECK(store.free_bytes() < area);
  std::printf("Store: save/load/rename/erase in all 8 slots, free %zu of %zu bytes\n",
              store.free_bytes(), area);
}

// Model-checked random operations. The model tracks each slot and checks
// the whole store after every step, so neighbours must stay intact.
void test_random_operations() {
  PresetStore store;
  const size_t area = store.free_bytes();
  bool used[kSlotCount] = {};
  char names[kSlotCount][kNameLength + 1] = {};
  Settings model[kSlotCount];
  Rng r{0xc0ffee};
  int saves = 0, refused = 0;
  for (int step = 0; step < 4000; ++step) {
    const int slot = int(r.range(0, kSlotCount - 1));
    const unsigned action = unsigned(r.range(0, 9));
    if (action < 5) {
      const unsigned percent = action < 2 ? 100 : 20;
      const Settings s = random_settings(r, percent);
      char name[kNameLength + 1];
      random_name(r, name);
      size_t total = 0;
      for (int i = 0; i < kSlotCount; ++i) if (used[i] && i != slot) total += blob_size(model[i]);
      const bool fits = total + blob_size(s) <= area;
      const bool ok = store.save(slot, name, s);
      CHECK(ok == fits);
      if (ok) {
        used[slot] = true;
        std::strcpy(names[slot], name);
        model[slot] = s;
        ++saves;
      } else {
        ++refused;
      }
    } else if (action < 7) {
      if (used[slot]) {
        char name[kNameLength + 1];
        random_name(r, name);
        CHECK(store.rename(slot, name));
        std::strcpy(names[slot], name);
      } else {
        CHECK(!store.rename(slot, "NOPE"));
      }
    } else if (action < 8) {
      store.erase(slot);
      used[slot] = false;
    } else {
      Settings out;
      const bool loaded = store.load(slot, out);
      CHECK(loaded == used[slot]);
      if (loaded) CHECK(same(out, model[slot]));
    }

    size_t total = 0;
    for (int i = 0; i < kSlotCount; ++i) {
      CHECK(store.used(i) == used[i]);
      char name[kNameLength + 1];
      store.name(i, name);
      if (used[i]) {
        CHECK(std::strcmp(name, names[i]) == 0);
        Settings out;
        CHECK(store.load(i, out) && same(out, model[i]));
        total += blob_size(model[i]);
      } else {
        CHECK(name[0] == 0);
      }
    }
    CHECK(store.free_bytes() == area - total);
    // Unused bytes stay zero, so unchanged data is never rewritten in EEPROM.
    for (size_t i = 2 + kMaxPacked + kSlotCount + total; i < PresetStore::size(); ++i)
      CHECK(store.image()[i] == 0);
    if (step % 200 == 0) {
      PresetStore copy;
      CHECK(copy.load_image(store.image()));
      CHECK(std::memcmp(copy.image(), store.image(), PresetStore::size()) == 0);
    }
  }
  std::printf("Random ops: 4000 save/rename/erase/load steps, %d saves, %d refused, all checked\n",
              saves, refused);
}

void test_overwrite_neighbours() {
  PresetStore store;
  Rng r{5};
  const Settings small_settings = typical_settings(r);
  const Settings big_settings = worst_settings();
  for (int i = 0; i < 3; ++i) CHECK(store.save(i, "MID", small_settings));
  CHECK(store.save(1, "BIGGER", big_settings));
  Settings out;
  CHECK(store.load(0, out) && same(out, small_settings));
  CHECK(store.load(2, out) && same(out, small_settings));
  CHECK(store.load(1, out) && same(out, big_settings));
  CHECK(store.save(1, "SMALL", small_settings));
  CHECK(store.load(0, out) && same(out, small_settings));
  CHECK(store.load(2, out) && same(out, small_settings));
  CHECK(store.load(1, out) && same(out, small_settings));
  char name[kNameLength + 1];
  store.name(2, name);
  CHECK(std::strcmp(name, "MID") == 0);
  std::printf("Overwrite: larger and smaller replacements keep neighbours intact\n");
}

void test_full_store() {
  const Settings worst = worst_settings();
  PresetStore full;
  int worst_fit = 0;
  for (int slot = 0; slot < kSlotCount; ++slot) {
    if (full.save(slot, "FULL", worst)) ++worst_fit;
  }
  CHECK(worst_fit < kSlotCount); // the slot space is smaller than 8 worst cases

  PresetStore typical_store;
  Rng r{9};
  int typical_fit = 0;
  for (int slot = 0; slot < kSlotCount; ++slot) {
    if (typical_store.save(slot, "TYPICAL", typical_settings(r))) ++typical_fit;
  }
  std::printf("Capacity: %d worst-case presets fit, %d typical presets fit (8 slots max)\n",
              worst_fit, typical_fit);

  // A refused save into an empty slot changes nothing, the live setup included.
  uint8_t snapshot[kPresetImageSize];
  std::memcpy(snapshot, full.image(), PresetStore::size());
  const size_t free_before = full.free_bytes();
  int refused = 0;
  for (int slot = worst_fit; slot < kSlotCount; ++slot) {
    CHECK(!full.save(slot, "NOROOM", worst));
    ++refused;
    CHECK(std::memcmp(snapshot, full.image(), PresetStore::size()) == 0);
  }
  CHECK(full.free_bytes() == free_before);

  // Replacing a used slot frees its own bytes, so the same size still fits,
  // and a smaller one does too.
  Settings current;
  CHECK(full.load(0, current));
  CHECK(full.save(0, "SAME", current));
  CHECK(full.save(0, "SMALL", typical_settings(r)));

  // The live setup has its own reserved area and always saves, even full.
  full.set_live(worst);
  Settings live;
  CHECK(full.live(live) && same(live, worst));
  std::printf("Full store: %d refused saves left the image byte-identical; live saves when full\n",
              refused);
}

void test_image_round_trip() {
  PresetStore a;
  Rng r{42};
  a.set_live(random_settings(r, 60));
  for (int slot = 0; slot < kSlotCount; slot += 2) a.save(slot, "IMG", random_settings(r, 30));
  PresetStore b;
  CHECK(b.load_image(a.image()));
  CHECK(std::memcmp(a.image(), b.image(), PresetStore::size()) == 0);
  Settings x, y;
  CHECK(a.live(x) && b.live(y) && same(x, y));
  uint8_t unknown[kPresetImageSize] = {};
  unknown[0] = 0x02;
  CHECK(!b.load_image(unknown));
}

void test_directory_and_live_damage() {
  PresetStore a;
  Rng r{11};
  const Settings s = random_settings(r, 50);
  CHECK(a.save(0, "ONE", s) && a.save(1, "TWO", s) && a.save(2, "THREE", s));

  // A corrupt slot becomes empty; the others are kept.
  uint8_t image[kPresetImageSize];
  std::memcpy(image, a.image(), PresetStore::size());
  PresetStore b;
  // Setting every name bit makes code 63, which the alphabet never uses.
  const size_t slot0_offset = 2 + kMaxPacked + kSlotCount;
  image[slot0_offset] |= 0x3f;
  CHECK(b.load_image(image));
  CHECK(!b.used(0) && b.used(1) && b.used(2));
  Settings out;
  CHECK(b.load(1, out) && same(out, s));

  // A bad directory drops every slot.
  std::memcpy(image, a.image(), PresetStore::size());
  image[2 + kMaxPacked] = 255;
  PresetStore c;
  CHECK(c.load_image(image));
  for (int i = 0; i < kSlotCount; ++i) CHECK(!c.used(i));
  CHECK(c.free_bytes() == PresetStore().free_bytes());

  // A bad live setup falls back to defaults and keeps the slots.
  std::memcpy(image, a.image(), PresetStore::size());
  image[1] = 0;
  PresetStore d;
  CHECK(d.load_image(image));
  Settings live;
  CHECK(d.live(live) && same(live, Settings{}));
  CHECK(d.used(0));
  std::printf("Damage: corrupt slot erased, bad directory drops slots, bad live setup -> defaults\n");
}

void test_legacy_import() {
  // Old v0.1.0 payload: version byte 2, then the raw Settings struct.
  uint8_t legacy[1 + 272] = {};
  legacy[0] = kLegacyVersion;
  Settings old;
  old.tempo = 15000;
  old.lanes[2].shape = Triangle;
  std::memcpy(legacy + 1, &old, sizeof old);
  Settings out;
  CHECK(import_legacy(legacy + 1, out));
  CHECK(same(out, old));

  PresetStore store;
  store.set_live(out);
  Settings live;
  CHECK(store.live(live) && same(live, out));
  Settings invalid;
  invalid.tempo = 0;
  std::memcpy(legacy + 1, &invalid, sizeof invalid);
  Settings rejected = out;
  CHECK(!import_legacy(legacy + 1, rejected));
  CHECK(same(rejected, out));
  std::printf("Legacy v2: import validated, invalid struct rejected\n");
}

void test_corruption() {
  Rng r{2024};
  int loaded_images = 0, rejected_images = 0;
  for (int iteration = 0; iteration < 2000; ++iteration) {
    PresetStore source;
    source.set_live(random_settings(r, 50));
    for (int slot = 0; slot < kSlotCount; ++slot) {
      if (r.chance(60)) source.save(slot, "NOISE", random_settings(r, 40));
    }
    uint8_t image[kPresetImageSize];
    std::memcpy(image, source.image(), PresetStore::size());
    const int mode = int(r.range(0, 2));
    if (mode == 0) {
      // Random byte flips.
      for (int flips = int(r.range(1, 8)); flips > 0; --flips)
        image[r.range(0, PresetStore::size() - 1)] = uint8_t(r.next());
    } else if (mode == 1) {
      // Truncation: the tail reads back as erased.
      const size_t cut = size_t(r.range(0, PresetStore::size() - 1));
      std::memset(image + cut, 0xff, PresetStore::size() - cut);
    } else {
      // Random noise everywhere except the version byte.
      for (size_t i = 1; i < PresetStore::size(); ++i) image[i] = uint8_t(r.next());
    }
    if (r.chance(5)) image[0] = uint8_t(r.next());

    PresetStore store;
    if (!store.load_image(image)) {
      ++rejected_images;
      CHECK(image[0] != kPresetVersion);
      continue;
    }
    ++loaded_images;
    Settings live;
    CHECK(store.live(live) && in_range(live));
    CHECK(store.free_bytes() <= PresetStore().free_bytes());
    for (int slot = 0; slot < kSlotCount; ++slot) {
      Settings out;
      if (store.load(slot, out)) CHECK(in_range(out));
      char name[kNameLength + 1];
      store.name(slot, name);
      CHECK(std::strlen(name) <= kNameLength);
    }
  }

  // Truncated or padded blobs must never decode.
  Rng q{3};
  for (int iteration = 0; iteration < 300; ++iteration) {
    const Settings s = random_settings(q, 70);
    uint8_t packed[kMaxPacked];
    const size_t length = pack_settings(s, packed);
    for (size_t n = 0; n <= kMaxPacked; ++n) {
      Settings out = Settings{};
      out.tempo = 4321;
      const bool ok = unpack_settings(packed, n, out);
      CHECK(ok == (n == length));
      if (!ok) CHECK(out.tempo == 4321);
    }
    // Random bytes may decode but must always be in range.
    uint8_t noise[kMaxPacked];
    const size_t noise_length = size_t(q.range(1, kMaxPacked));
    for (auto& b : noise) b = uint8_t(q.next());
    Settings out;
    if (unpack_settings(noise, noise_length, out)) CHECK(in_range(out));
  }
  std::printf("Corruption: 2000 damaged images (%d loaded, %d rejected), truncation checked\n",
              loaded_images, rejected_images);
}

// A blank rename must not make a used slot look empty: it shows "SLOT n".
void test_blank_names() {
  PresetStore store;
  Rng r{3};
  CHECK(store.save(4, "SLOT", typical_settings(r)));
  CHECK(store.rename(4, "        "));
  char name[kNameLength + 1];
  store.name(4, name);
  CHECK(std::strcmp(name, "SLOT 5") == 0);
  CHECK(store.used(4));
  CHECK(store.rename(4, "AB"));
  store.name(4, name);
  CHECK(std::strcmp(name, "AB") == 0);
  std::printf("Names: a blank name shows SLOT n on a used slot\n");
}

// Every character a name may use has a glyph in the font. Glyph index is the
// character code minus 32, six bytes each; the space is the only blank one.
void test_name_glyphs() {
  CHECK(kNameChars[0] == ' ');
  for (unsigned i = 1; i < kNameCodes; ++i) {
    const uint8_t* glyph = ssd1306xled_font6x8 + 6 * (kNameChars[i] - 32);
    bool drawn = false;
    for (int column = 0; column < 6; ++column) drawn = drawn || glyph[column] != 0;
    if (!drawn) std::fprintf(stderr, "no glyph for '%c'\n", kNameChars[i]);
    CHECK(drawn);
  }
  std::printf("Font: all %u name characters have a glyph\n", kNameCodes - 1);
}

void print_sizes() {
  Rng r{8};
  const Settings typical = typical_settings(r);
  std::printf("Sizes (bytes):\n");
  size_report("default setup", blob_size(Settings{}) - kNameBytes);
  size_report("typical setup", blob_size(typical) - kNameBytes);
  size_report("worst case", kMaxPacked);
  PresetStore empty;
  std::printf("  slot space %zu bytes; image %zu bytes\n", empty.free_bytes(), PresetStore::size());
}
} // namespace

int main() {
  test_round_trips();
  test_extremes();
  test_worst_case_size();
  test_store_basics();
  test_random_operations();
  test_overwrite_neighbours();
  test_full_store();
  test_image_round_trip();
  test_directory_and_live_damage();
  test_legacy_import();
  test_corruption();
  test_blank_names();
  test_name_glyphs();
  print_sizes();
  std::printf("grid_presets: all tests passed\n");
  return 0;
}
