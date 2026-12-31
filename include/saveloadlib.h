// saveloadlib.h
// this version is based on code from copilot suggestions.
#pragma once
#include "shared_debug.h"
#include <Arduino.h>
#include <new>
#include <stdint.h>
#include <stdlib.h>
#include <utility>

// Native test stubs may not provide a full Print type definition.
// A forward declaration is enough for the Print& API declarations below.
class Print;

// Platform file systems
#if defined(ENABLE_SD)
  #include <SD.h>
#endif
#if defined(ENABLE_LITTLEFS)
  #include <LittleFS.h>
#endif

#include "LinkedList.h"

// #include <cstdint>
// #include <cstddef>
// #include <cstring>

// Tune these for your device
#ifndef SL_MAX_CHILDREN
#define SL_MAX_CHILDREN 24
#endif
#ifndef SL_MAX_SETTINGS
#define SL_MAX_SETTINGS 24
#endif
#ifndef SL_MAX_LINE
#define SL_MAX_LINE 512
#endif

// ---------------------------------------------------------------------------
// Library and file-format version identifiers.
// SL_LIB_VERSION must be kept in sync with the "version" field in library.json.
// Bump SL_FILE_FORMAT_VERSION (integer) when the on-disk format changes in a
// backwards-incompatible way; reset it to 1 on major lib version bumps.
// Both values are written as comment lines at the top of every saved file and
// are safely ignored during loading.
// ---------------------------------------------------------------------------
#define SL_LIB_VERSION            "0.0.9"
#define SL_FILE_FORMAT_VERSION    1
#define SL_FILE_FORMAT_VERSION_STR "1"

// ---------------------------------------------------------------------------
// Save scope masks — each setting slot carries a bitmask of the scopes it
// belongs to.  Save and load operations accept a scope mask and only visit
// slots whose mask intersects the requested mask.
//
// Canonical load order: SL_SCOPE_SYSTEM → SL_SCOPE_PROJECT → SL_SCOPE_SCENE
// Later loads override earlier ones for settings that appear in multiple scopes.
// ---------------------------------------------------------------------------
using sl_scope_t = uint8_t;
static constexpr sl_scope_t SL_SCOPE_SYSTEM  = 0x01;  // bit 0 — device-wide settings
static constexpr sl_scope_t SL_SCOPE_PROJECT = 0x02;  // bit 1 — project/song settings
static constexpr sl_scope_t SL_SCOPE_SCENE = 0x04;  // bit 2 — per-scene settings
static constexpr sl_scope_t SL_SCOPE_ROUTING = 0x08;  // bit 3 — MIDI routing / connection matrix
// bit 4 — recalled by a clip / snapshot: the sound of one lane or device, as
// opposed to its wiring.  Opt-in: add it alongside SL_SCOPE_SCENE on settings
// that a clip should bring back.  Leave it off things a clip must not touch
// (lock state, modulation routing, parameter ranges).  Note SL_SCOPE_ALL (the
// default mask) includes this bit too.
static constexpr sl_scope_t SL_SCOPE_CLIP    = 0x10;
// Old name for SL_SCOPE_CLIP, kept so existing code still builds.
static constexpr sl_scope_t SL_SCOPE_SNAPSHOT = SL_SCOPE_CLIP;
// bits 5..7 reserved for future levels
static constexpr sl_scope_t SL_SCOPE_ALL     = 0xFF;  // default: slot belongs to every scope

// ---------------------------------------------------------------------------
// Scope debug helpers — sl_scope_to_string() and sl_scope_from_string()
// ---------------------------------------------------------------------------

// Entry mapping a single scope bit to its canonical name.
struct sl_scope_entry {
    sl_scope_t  mask;
    const char* name;
};

// Single source of truth for scope bit↔name mapping.
// Add new SL_SCOPE_* bits here; both helper functions pick them up automatically.
static const sl_scope_entry sl_scope_entries[] = {
    { SL_SCOPE_SYSTEM,  "SL_SCOPE_SYSTEM"  },
    { SL_SCOPE_PROJECT, "SL_SCOPE_PROJECT" },
    { SL_SCOPE_SCENE,   "SL_SCOPE_SCENE"   },
    { SL_SCOPE_ROUTING, "SL_SCOPE_ROUTING" },
    { SL_SCOPE_CLIP,    "SL_SCOPE_CLIP"    },
};
static constexpr size_t SL_SCOPE_ENTRY_COUNT = sizeof(sl_scope_entries) / sizeof(sl_scope_entries[0]);

// Returns a human-readable string like "SL_SCOPE_PROJECT|SL_SCOPE_SCENE".
// SL_SCOPE_ALL (0xFF) is returned as the literal "SL_SCOPE_ALL".
// An unrecognised bitmask falls back to a hex representation, e.g. "0x10".
static inline const char* sl_scope_to_string(sl_scope_t mask) {
    if (mask == SL_SCOPE_ALL) return "SL_SCOPE_ALL";
    static char result[128];
    result[0] = '\0';
    for (size_t i = 0; i < SL_SCOPE_ENTRY_COUNT; ++i) {
        if (mask & sl_scope_entries[i].mask) {
            if (result[0] != '\0') strcat(result, "|");
            strcat(result, sl_scope_entries[i].name);
        }
    }
    if (result[0] == '\0')
        snprintf(result, sizeof(result), "0x%02X", (unsigned)mask);
    return result;
}

// Parses a string like "SL_SCOPE_PROJECT|SL_SCOPE_SCENE" and returns the
// equivalent bitmask.  Tokens are separated by '|'; surrounding whitespace is
// stripped.  "SL_SCOPE_ALL" is handled as a special case.  Unknown tokens are
// silently skipped (result is 0 for a completely unrecognised string).
static inline sl_scope_t sl_scope_from_string(const char* str) {
    if (!str) return 0;
    if (strcmp(str, "SL_SCOPE_ALL") == 0) return SL_SCOPE_ALL;
    sl_scope_t result = 0;
    char buf[128];
    strncpy(buf, str, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    char* token = strtok(buf, "|");
    while (token) {
        // trim leading whitespace
        while (*token == ' ' || *token == '\t') ++token;
        // trim trailing whitespace
        char* end = token + strlen(token);
        while (end > token && (*(end-1) == ' ' || *(end-1) == '\t')) *(--end) = '\0';
        for (size_t i = 0; i < SL_SCOPE_ENTRY_COUNT; ++i) {
            if (strcmp(token, sl_scope_entries[i].name) == 0) {
                result |= sl_scope_entries[i].mask;
                break;
            }
        }
        token = strtok(nullptr, "|");
    }
    return result;
}

extern const char *warning_label;
extern char linebuf[SL_MAX_LINE];

// trim in-place (removes leading/trailing whitespace and CR/LF)
static inline void sl_trim_inplace(char* s) {
  if (!s) return;
  // trim leading
  char* p = s;
  while (*p && (*p == ' ' || *p == '\t')) ++p;
  if (p != s) memmove(s, p, strlen(p) + 1);
  // trim trailing
  size_t L = strlen(s);
  while (L && (s[L-1] == ' ' || s[L-1] == '\t' || s[L-1] == '\r' || s[L-1] == '\n')) s[--L] = '\0';
}

static inline uint16_t sl_fnv1a_16(const char* s) {
  if (!s) {
    return 0;
  }
  uint32_t h = 2166136261u;
  while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; }
  return (uint16_t)((h >> 16) ^ (h & 0xFFFF));
}

#ifndef SL_MAX_LABEL
#define SL_MAX_LABEL 48   // max bytes (incl. NUL) copied by set_label(); also a safety cap
#endif

#include "sl_arena.h"  // provides SL_ArenaBase, sl_setting_arena, sl_set_setting_arena

// Forward declaration: sl_label_intern() is defined later in this file
static inline const char* sl_label_intern(const char* lbl);

struct SL_SnapshotValue {
  unsigned char* bytes = nullptr;
  size_t capacity = 0;
  size_t size = 0;

  template<typename Value>
  bool set(const Value& value) {
    if (!bytes || sizeof(Value) > capacity) return false;
    memcpy(bytes, &value, sizeof(Value));
    size = sizeof(Value);
    return true;
  }

  template<typename Value>
  Value get() const {
    Value value{};
    if (bytes && size >= sizeof(Value)) memcpy(&value, bytes, sizeof(Value));
    return value;
  }

  bool set_bytes(const unsigned char* source, size_t source_size) {
    if (!bytes || !source || source_size > capacity) return false;
    memcpy(bytes, source, source_size);
    size = source_size;
    return true;
  }
};

struct SL_PreparedValue {
  unsigned char* bytes;
  size_t capacity;
  size_t size = 0;

  template<typename Value> bool set(Value value) {
    if (sizeof(value) > capacity) return false;
    memcpy(bytes, &value, sizeof(value));
    size = sizeof(value);
    return true;
  }

  template<typename Value> Value get() const {
    Value value;
    memcpy(&value, bytes, sizeof(value));
    return value;
  }

  bool set_hex_bytes(const char* text, size_t count) {
    if (count > capacity || strlen(text) != count * 2) return false;
    for (size_t index = 0; index < count; ++index) {
      const int high = hex_digit(text[index * 2]);
      const int low = hex_digit(text[index * 2 + 1]);
      if (high < 0 || low < 0) return false;
      bytes[index] = static_cast<unsigned char>((high << 4) | low);
    }
    size = count;
    return true;
  }

private:
  static int hex_digit(char digit) {
    if (digit >= '0' && digit <= '9') return digit - '0';
    if (digit >= 'a' && digit <= 'f') return digit - 'a' + 10;
    if (digit >= 'A' && digit <= 'F') return digit - 'A' + 10;
    return -1;
  }
};

struct SaveableSettingBase {
  // 4-byte pointer instead of a 48-byte inline buffer.
  // Points to arena memory, heap memory, or a string literal — see set_label() / set_label_static().
  const char* label = "";
  const char* category_name = "";  // always a string literal pointer
  uint16_t label_hash = 0;         // FNV-1a 16-bit hash of label; kept in sync by set_label/set_label_static

  // Copy lbl into the label intern pool (if interning succeeds), else fall back to arena/heap.
  // Safe for temporaries, stack buffers, and dynamically-built strings.
  // Uses at most SL_MAX_LABEL-1 chars + NUL.
  // Deduplicates repeated labels (e.g., "steps", "pulses", etc. across 25 patterns).
  void set_label(const char* lbl) {
    if (!lbl || !*lbl) { label = ""; label_hash = 0; return; }
    
    // Try to intern the label first (deduplicates repeated strings)
    const char* interned = sl_label_intern(lbl);
    if (interned && *interned) {
      label = interned;
      label_hash = sl_fnv1a_16(label);
      return;
    }
    
    // Fallback: allocate from arena or heap (when label pool is full or label too long)
    size_t n = strlen(lbl);
    if (n >= SL_MAX_LABEL) n = SL_MAX_LABEL - 1;
    // Allocate n+1 bytes: from arena if available (fast, no heap scan), else heap.
    // Settings are permanent so the allocation is intentionally never freed.
    char* buf = sl_setting_arena
              ? (char*)sl_setting_arena->allocate(n + 1, 1u)
              : (char*)::operator new(n + 1);
    if (buf) { memcpy(buf, lbl, n); buf[n] = '\0'; label = buf; }
    else {
      // Arena (or heap) is full — borrow the incoming pointer as a last resort.
      // This is unsafe if lbl is a temporary, but avoids a crash.
      if (sl_setting_arena)
        Warn_printf("SL_Arena: full, falling back to borrowed pointer for label '%s' (%u bytes)\n",
                      lbl, (unsigned)(n + 1));
      label = lbl;
    }
    label_hash = sl_fnv1a_16(label);
  }

  // Store pointer directly — NO copy, zero allocation.
  // ONLY safe when lbl is a string literal or otherwise permanently allocated
  // (e.g. a member array, a global, or a pointer whose lifetime exceeds the setting).
  void set_label_static(const char* lbl) {
    label = lbl ? lbl : "";
    label_hash = sl_fnv1a_16(label);
  }

  void set_category(const char* cat) {
    category_name = cat ? cat : "";
  }

  virtual const char* get_line() = 0; // returns "key=value" or "value"
  virtual bool parse_key_value(const char* key, const char* value) = 0;
  virtual bool prepare_value(const char*, SL_PreparedValue&) { return false; }
  virtual void commit_prepared_value(const SL_PreparedValue&) {}

  // Opt-in RAM snapshot interface.  Snapshot storage is caller-owned so Session
  // baselines and clips can allocate it from their existing arena/PSRAM budget.
  virtual bool capture_snapshot(SL_SnapshotValue&) { return false; }
  virtual bool snapshot_matches(const SL_SnapshotValue&) const { return false; }
  virtual bool snapshot_values_equal(const SL_SnapshotValue& first, const SL_SnapshotValue& second) const {
    return first.size == second.size 
          && first.bytes 
          && second.bytes 
          && memcmp(first.bytes, second.bytes, first.size) == 0;
  }
  virtual size_t snapshot_size() const { return 0; }
  virtual bool snapshot_text(const SL_SnapshotValue&, char*, size_t) const { return false; }
  // The other way: a value as text (as snapshot_text() or a saved file writes it, without the
  // "label=") into snapshot bytes, without touching the live value. False if this type can't.
  virtual bool snapshot_from_text(const char*, SL_SnapshotValue&) const { return false; }
  virtual bool prepare_snapshot_value(const SL_SnapshotValue&, SL_PreparedValue&) { return false; }
  virtual void commit_snapshot_value(const SL_PreparedValue& prepared) {
    commit_prepared_value(prepared);
  }

  virtual size_t heap_size() const { return sizeof(SaveableSettingBase); }
  virtual ~SaveableSettingBase() {}

  // When a global arena is registered via sl_set_setting_arena(), all
  // `new LSaveableSetting<>()` / `new SaveableSetting<>()` etc. calls
  // automatically use bump allocation from that arena — no source changes
  // needed in setup_saveable_settings().  Falls back to ::operator new if
  // no arena is set (so the library works as-is on any platform).
  static void* operator new(size_t sz) {
    if (sl_setting_arena) {
      void* p = sl_setting_arena->allocate(sz, 8u); // 8-byte align: safe for any member type
      if (p) return p;
      Serial_printf("SL_Arena: full, falling back to heap for %u bytes\n", (unsigned)sz);
    }
    return ::operator new(sz);
  }
  // Arena-owned pointers are freed at arena reset(); heap allocations go to ::delete.
  static void operator delete(void* p) noexcept {
    if (sl_setting_arena && sl_setting_arena->owns(p)) return;
    ::operator delete(p);
  }
};

struct ISaveableSettingHost;

// Optional: lets a project save a value other than the live one, e.g. when something temporary is on
// top of it. Asked for each setting as it's saved: write "label=value" (as snapshot_text() does) to out
// and return true, or return false to save the live value. Return true with out left empty to leave the
// setting out of the file. Set it around a save, then clear it.
using SL_SaveValue = bool (*)(ISaveableSettingHost* owner, SaveableSettingBase* setting, char* out, size_t out_size);

inline SL_SaveValue& sl_save_value() {
  static SL_SaveValue save_value = nullptr;
  return save_value;
}

inline void sl_set_save_value(SL_SaveValue save_value) { sl_save_value() = save_value; }

// The text to save for a setting, without its "label=", or nullptr to leave it out. Use it before the
// next call.
inline const char* sl_value_to_save(ISaveableSettingHost* owner, SaveableSettingBase* setting) {
  static char replaced[SL_MAX_LINE];
  const char* line = nullptr;
  replaced[0] = '\0';
  if (sl_save_value() && sl_save_value()(owner, setting, replaced, sizeof(replaced))) {
    if (replaced[0] == '\0') return nullptr;
    line = replaced;
  } else {
    line = setting->get_line();
  }
  const char* equals = strchr(line, '=');
  return equals ? equals + 1 : line;
}

struct SL_ChangeBinding {
  ISaveableSettingHost* owner;
  SaveableSettingBase* setting;
  void* context;
    uintptr_t token;
    bool (*read_value)(void*, uintptr_t, char*, size_t);
    bool (*write_value)(void*, uintptr_t, const char*);

  SL_ChangeBinding()
      : owner(nullptr), setting(nullptr), context(nullptr), token(0), read_value(nullptr), write_value(nullptr) {}
};

// Print callback signature for each setting line (declared here so ISaveableSettingHost can use it)
using SL_PrintCallback = void(*)(const char* line, void* user_ctx);

// ---------------------------------------------------------------------------
// Segment-string intern pool — shared storage for all path_segment strings.
// Replaces the per-node path_segment_buf[32] inline buffer.  Duplicate strings
// (e.g. "EuclidianPattern" used by 25 nodes) occupy pool space only once.
// ---------------------------------------------------------------------------
#ifndef SL_SEG_POOL_SIZE
#define SL_SEG_POOL_SIZE 4096
#endif

extern char     sl_seg_pool[];
extern uint16_t sl_seg_pool_used;

// Intern a segment string. Returns pointer into pool; deduplicates identical
// strings. Returns "" for null/empty. On overflow, returns input pointer
// unchanged (safe for literals; prints a warning).
static inline const char* sl_seg_intern(const char* seg) {
    if (!seg || !seg[0]) return "";
    const char* p       = sl_seg_pool;
    const char* pool_end = sl_seg_pool + sl_seg_pool_used;
    while (p < pool_end) {
        if (strcmp(p, seg) == 0) return p;
        p += strlen(p) + 1;
    }
    size_t n = strlen(seg);
    if (n >= 32) n = 31;  // matches PATH_SEG_MAX - 1
    if ((size_t)(sl_seg_pool_used + n + 1) > SL_SEG_POOL_SIZE) {
        Serial_printf("SL_WARNING: sl_seg_pool full, path segment '%s' not interned\n", seg);
        return seg;
    }
    char* dst = sl_seg_pool + sl_seg_pool_used;
    memcpy(dst, seg, n);
    dst[n] = '\0';
    sl_seg_pool_used = (uint16_t)(sl_seg_pool_used + n + 1);
    return dst;
}

// ---------------------------------------------------------------------------
// Label-string intern pool — shared storage for all setting label strings.
// Deduplicates common labels like "steps", "pulses", "rotation", "duration"
// across multiple setting instances (e.g., 25 patterns × 5 labels = 125 copies
// of the same strings; interning saves ~1-2 KB).
// ---------------------------------------------------------------------------
#ifndef SL_LABEL_POOL_SIZE
#define SL_LABEL_POOL_SIZE 2048
#endif

extern char     sl_label_pool[];
extern uint16_t sl_label_pool_used;

// Intern a label string. Returns pointer into pool; deduplicates identical
// strings. Returns "" for null/empty. On overflow, returns input pointer
// unchanged (safe for literals; prints a warning).
// Max label size is SL_MAX_LABEL (defined in saveloadlib.h as 48 bytes).
static inline const char* sl_label_intern(const char* lbl) {
    if (!lbl || !lbl[0]) return "";
    const char* p       = sl_label_pool;
    const char* pool_end = sl_label_pool + sl_label_pool_used;
    while (p < pool_end) {
        if (strcmp(p, lbl) == 0) return p;
        p += strlen(p) + 1;
    }
    size_t n = strlen(lbl);
    if (n >= SL_MAX_LABEL) n = SL_MAX_LABEL - 1;
    if ((size_t)(sl_label_pool_used + n + 1) > SL_LABEL_POOL_SIZE) {
        Serial_printf("SL_WARNING: sl_label_pool full (%u/%u bytes), label '%s' not interned\n",
                                  sl_label_pool_used, SL_LABEL_POOL_SIZE, lbl);
        return lbl;
    }
    char* dst = sl_label_pool + sl_label_pool_used;
    memcpy(dst, lbl, n);
    dst[n] = '\0';
    sl_label_pool_used = (uint16_t)(sl_label_pool_used + n + 1);
    return dst;
}

struct ISaveableSettingHost {
  // Define child/setting entry types first, before they're used in member declarations
  struct ChildEntry   { ISaveableSettingHost* host; };
  // mask: bitmask of SL_SCOPE_* values — which save/load scopes this slot participates in.
  struct SettingEntry { SaveableSettingBase* setting; sl_scope_t mask; };

  // Group pointer-sized fields first to minimize alignment padding.
  const char* path_segment = "";
  // Arrays injected by SHStorage<NCH,NSET> — NOT owned by this base; never nullptr after construction
  ChildEntry*   children    = nullptr;
  SettingEntry* settings    = nullptr;
  
  // Then group uint16_t and uint8_t fields
  uint16_t seg_hash = 0;
  uint8_t max_children      = 0;
  uint8_t max_settings      = 0;
  uint8_t child_count       = 0;
  uint8_t setting_count     = 0;

  static constexpr size_t PATH_SEG_MAX = 32;  // kept for set_path_segment_fmt local buffer

  virtual void set_path_segment(const char* seg) {
    if (!seg) {
      this->path_segment = "";
      this->seg_hash = 0;
      return;
    }
    this->path_segment = sl_seg_intern(seg);
    if (this->path_segment[0] == '\0') {
      Warn_println("SL_WARNING: empty path segment may cause collisions between child settings");
    }
    this->seg_hash = sl_fnv1a_16(this->path_segment);
  }

  // Override to return a dynamically-computed segment (e.g. a virtual label).
  // sl_setup_all() calls this via virtual dispatch after construction, so it is safe
  // to return get_label() or any other virtual value here.
  // Default: return the value set by set_path_segment().
  virtual const char* get_path_segment() const { return path_segment; }

  virtual void set_path_segment_fmt(const char *fmt, ... ) {
    char buf[PATH_SEG_MAX];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, PATH_SEG_MAX, fmt, args);
    va_end(args);
    set_path_segment(buf);
  }

  virtual void register_child(ISaveableSettingHost* child) {
    if (child_count < max_children && child) {
      children[child_count].host = child;
      child_count++;
    } else if (child_count >= max_children) {
      Serial_printf("SL_WARNING: failed to register_child with path segment '%s' in host '%s' - max children of %i reached\n", child ? child->path_segment : "null", this->path_segment, max_children);
    }
  }
  // Register a saveable setting slot.
  // mask:         scope bitmask (SL_SCOPE_* constants).  Defaults to SL_SCOPE_ALL so
  //               existing registrations continue to participate in every scope.
  // allow_replace: if true, attempt to replace an existing slot with the same label first
  //               (the slot's existing mask is preserved when replacing).
  // returns true on success
  virtual bool register_setting(SaveableSettingBase* setting, sl_scope_t mask = SL_SCOPE_ALL, bool allow_replace = false) {
    if (!setting || !setting->label || !setting->label[0]) return false;

    if (allow_replace) {
      // replace_setting_by_label keeps the slot's existing mask unchanged
      if (replace_setting_by_label(setting->label, setting)) return true;
    }

    if (setting_count < max_settings) {
      settings[setting_count].setting = setting;
      settings[setting_count].mask    = mask;
      ++setting_count;
      return true;
    }

    // no space
    Serial_printf("SL_WARNING: failed to register setting '%s' in host '%s' - max settings of %i reached\n", setting->label, this->path_segment, max_settings);
    return false;
  }

  // in ISaveableSettingHost
  bool saveable_settings_setup = false;
  virtual void setup_saveable_settings() {
    // default: do nothing
    // if (Serial) Serial.printf("Base setup_saveable_settings for host '%s' (%p), free ram is %u\n", this->path_segment, this, rp2040.getFreeHeap());
  }

  // helper find
  int find_setting_index(const char* label) {
    if (!label) return -1;
    uint16_t h = sl_fnv1a_16(label);
    for (int i = 0; i < (int)setting_count; ++i) {
      if (settings[i].setting->label_hash == h && strcmp(settings[i].setting->label, label) == 0) return i;
    }
    return -1;
  }

  // Replace the setting object held in an existing slot, or add a new slot.
  // When replacing: the slot's mask is intentionally preserved — it belongs to the
  //   slot, not the setting object, so changing the object doesn't change scope membership.
  // When adding (allow_add=true): the new slot receives add_mask.
  bool replace_setting_by_label(const char* label, SaveableSettingBase* newSetting, bool allow_add = false, sl_scope_t add_mask = SL_SCOPE_ALL) {
    if (!label || !newSetting) return false;
    int idx = find_setting_index(label);
    if (idx >= 0) {
      settings[idx].setting = newSetting;
      // mask not changed: belongs to the slot, not the object
      return true;
    }
    if (allow_add) {
      return register_setting(newSetting, add_mask, false);
    }
    return false;
  }

  // Hook for nodes that have dynamic (runtime-generated) entries not stored in settings[].
  // Called by sl_print_recursive after iterating registered settings, so they appear in showtree.
  // prefix already includes this node's own path_segment (i.e. it is the full parent path of any
  // dynamic key, matching what save_recursive passes to _emit_routing_lines etc.).
  // Default: no-op.
  virtual void print_dynamic_entries(const char* /*prefix*/, SL_PrintCallback /*cb*/, void* /*ctx*/, sl_scope_t /*scope*/) {}

  // Called by sl_notify_after_load() on every host in the tree after a load completes.
  // Override to re-apply any derived state that depends on loaded settings
  // (e.g. re-applying a per-section time signature after the arranger settings are restored).
  // Default: no-op.
  virtual void on_after_load() {}

    virtual bool resolve_dynamic_change_binding(char** /*segments*/, int /*seg_count*/,
      sl_scope_t /*scope*/, SL_ChangeBinding& /*binding*/) { return false; }
    bool resolve_change_binding(char** segments, int seg_count, sl_scope_t scope,
      SL_ChangeBinding& binding);

  bool remove_setting_by_label(const char* label) {
    int idx = find_setting_index(label);
    if (idx < 0) return false;
    // shift left to compact array
    for (int i = idx; i + 1 < (int)setting_count; ++i) settings[i] = settings[i + 1];
    --setting_count;
    return true;
  }


  // Save recursion.
  // scope defaults to SL_SCOPE_ALL so the full tree is written when no scope is specified.
  virtual void save_recursive(char* prefix, size_t prefix_len, void (*output_cb)(const char*), sl_scope_t scope = SL_SCOPE_ALL) {
    static char out[SL_MAX_LINE];  // safe static: written then immediately consumed before recursion
    for (uint8_t i = 0; i < setting_count; ++i) {
      if (!(settings[i].mask & scope)) {
        continue;  // not in the requested scope
      }
      const char* val = sl_value_to_save(this, settings[i].setting);
      if (!val) continue;
      if (prefix_len == 0) {
        snprintf(out, SL_MAX_LINE, "%s=%s", settings[i].setting->label, val);
      } else {
        snprintf(out, SL_MAX_LINE, "%s~%s=%s", prefix, settings[i].setting->label, val);
      }
      output_cb(out);
    }
    for (uint8_t c = 0; c < child_count; ++c) {
      if (!children[c].host) {
        continue;
      }
      const char* cseg = children[c].host->get_path_segment();
      char newpref[SL_MAX_LABEL * 4];  // fits max nesting depth with short segment names
      if (prefix_len == 0) snprintf(newpref, sizeof(newpref), "%s", cseg);
      else snprintf(newpref, sizeof(newpref), "%s~%s", prefix, cseg);
      children[c].host->save_recursive(newpref, strlen(newpref), output_cb, scope);
    }
  }

  // Context-based variant: allows capturing state in plain C callbacks (e.g. to push
  // lines into a LinkedList).  Mirrors the logic of the callback-only overload exactly.
  virtual void save_recursive(char* prefix, size_t prefix_len, void (*output_cb)(const char*, void*), void* ctx, sl_scope_t scope = SL_SCOPE_ALL) {
    static char out[SL_MAX_LINE];
    for (uint8_t i = 0; i < setting_count; ++i) {
      if (!(settings[i].mask & scope)) continue;
      const char* val = sl_value_to_save(this, settings[i].setting);
      if (!val) continue;
      if (prefix_len == 0) {
        snprintf(out, SL_MAX_LINE, "%s=%s", settings[i].setting->label, val);
      } else {
        snprintf(out, SL_MAX_LINE, "%s~%s=%s", prefix, settings[i].setting->label, val);
      }
      output_cb(out, ctx);
    }
    for (uint8_t c = 0; c < child_count; ++c) {
      if (!children[c].host) continue;
      const char* cseg = children[c].host->get_path_segment();
      char newpref[SL_MAX_LABEL * 4];
      if (prefix_len == 0) snprintf(newpref, sizeof(newpref), "%s", cseg);
      else snprintf(newpref, sizeof(newpref), "%s~%s", prefix, cseg);
      children[c].host->save_recursive(newpref, strlen(newpref), output_cb, ctx, scope);
    }
  }

  // Load line: segments are in-place tokenised pointers.
  // A slot is only applied when (slot.mask & scope) != 0, preventing a scope-specific
  // file from overwriting settings that don't belong to that scope.
  // scope defaults to SL_SCOPE_ALL so all slots are matched when no scope is specified.
  virtual bool load_line(char** segments, int seg_count, const char* value, sl_scope_t scope = SL_SCOPE_ALL) {
    if (seg_count == 1) {
      const char* key = segments[0];
      uint16_t h = sl_fnv1a_16(key);
      for (uint8_t i = 0; i < setting_count; ++i) {
        if (settings[i].setting->label_hash == h && strcmp(settings[i].setting->label, key) == 0) {
          if (!(settings[i].mask & scope)) return false;  // scope mismatch: do not apply
          return settings[i].setting->parse_key_value(key, value);
        }
      }
      return false;
    }
    const char* seg0 = segments[0];
    uint16_t h0 = sl_fnv1a_16(seg0);
    for (uint8_t c = 0; c < child_count; ++c) {
      if (children[c].host->seg_hash == h0 && strcmp(children[c].host->get_path_segment(), seg0) == 0) {
        return children[c].host->load_line(segments + 1, seg_count - 1, value, scope);
      }
    }
    return false;
  }

  virtual ~ISaveableSettingHost() {}
};

inline bool ISaveableSettingHost::resolve_change_binding(char** segments, int seg_count,
    sl_scope_t scope, SL_ChangeBinding& binding) {
  if (!segments || seg_count <= 0) return false;
  if (seg_count == 1) {
    int index = find_setting_index(segments[0]);
    if (index >= 0) {
      if (!(settings[index].mask & scope)) return false;
      binding.owner = this;
      binding.setting = settings[index].setting;
      return true;
    }
    return resolve_dynamic_change_binding(segments, seg_count, scope, binding);
  }
  uint16_t hash = sl_fnv1a_16(segments[0]);
  for (uint8_t i = 0; i < child_count; ++i) {
    ISaveableSettingHost* child = children[i].host;
    if (child && child->seg_hash == hash && strcmp(child->get_path_segment(), segments[0]) == 0)
      return child->resolve_change_binding(segments + 1, seg_count - 1, scope, binding);
  }
  return resolve_dynamic_change_binding(segments, seg_count, scope, binding);
}

// Optional: lets a project keep loading files saved before something was renamed. The function is given
// each line as it's read, before anything looks at it. To change it, write the new line to out and
// return true. It can be called more than once for the same line.
using SL_LineRenamer = bool (*)(const char* line, char* out, size_t out_size);

inline SL_LineRenamer& sl_line_renamer() {
  static SL_LineRenamer renamer = nullptr;
  return renamer;
}

inline void sl_set_line_renamer(SL_LineRenamer renamer) { sl_line_renamer() = renamer; }

// The line to use: line itself, or buffer if the renamer changed it.
inline const char* sl_renamed_line(const char* line, char* buffer, size_t buffer_size) {
  if (!line || !sl_line_renamer() || !sl_line_renamer()(line, buffer, buffer_size)) return line;
  return buffer;
}

using SL_ChangeSetAlloc = void* (*)(size_t);
using SL_ChangeSetFree = void (*)(void*);
using SL_ChangeSetOutput = void (*)(const char*, void*);
using SL_ChangeSetFilter = bool (*)(const char*, void*);
using SL_SnapshotFilter = bool (*)(SaveableSettingBase*, void*);

static inline void* sl_changeset_default_alloc(size_t size);
static inline void sl_changeset_default_free(void* memory);

struct SL_SnapshotEntry {
  ISaveableSettingHost* owner;
  SaveableSettingBase* setting;
  unsigned char* bytes;
  size_t size;
};

class SL_SnapshotSet {
public:
  SL_SnapshotEntry* entries;
  size_t count;

  explicit SL_SnapshotSet(SL_ChangeSetAlloc alloc = sl_changeset_default_alloc,
      SL_ChangeSetFree free = sl_changeset_default_free)
      : entries(nullptr), count(0), alloc_(alloc), free_(free), block_(nullptr), block_owner_(nullptr) {}

  ~SL_SnapshotSet() { clear(); }

  SL_SnapshotSet(const SL_SnapshotSet&) = delete;
  SL_SnapshotSet& operator=(const SL_SnapshotSet&) = delete;

  void clear() {
    if (block_) free_(block_owner_);
    block_owner_ = nullptr;
    block_ = nullptr;
    entries = nullptr;
    count = 0;
  }

  size_t size() const { return count; }

  bool capture_host(ISaveableSettingHost* root, sl_scope_t scope,
      SL_SnapshotFilter filter = nullptr, void* filter_context = nullptr) {
    clear();
    if (!root) return false;

    size_t needed_entries = 0;
    size_t needed_bytes = 0;
    if (!count_capture_entries(root, scope, filter, filter_context,
        needed_entries, needed_bytes)) return false;

    if (needed_entries == 0) return true;
    if (needed_entries > SIZE_MAX / sizeof(SL_SnapshotEntry)) return false;
    const size_t entry_bytes = needed_entries * sizeof(SL_SnapshotEntry);
    if (needed_bytes > SIZE_MAX - entry_bytes) return false;
    block_owner_ = alloc_(entry_bytes + needed_bytes);
    if (!block_owner_) return false;
    block_ = block_owner_;
    entries = static_cast<SL_SnapshotEntry*>(block_owner_);

    unsigned char* data = reinterpret_cast<unsigned char*>(block_owner_) + entry_bytes;
    count = 0;
    if (!fill_capture_entries(root, scope, filter, filter_context, data)) {
      clear();
      return false;
    }
    return true;
  }

  const SL_SnapshotEntry* find(ISaveableSettingHost* owner,
      SaveableSettingBase* setting) const {
    for (size_t index = 0; index < count; ++index)
      if (entries[index].owner == owner && entries[index].setting == setting)
        return &entries[index];
    return nullptr;
  }

  // As find(), trying `index` first: two captures of the same tree list their settings in the same
  // order, so comparing them is then one step per entry instead of a search.
  const SL_SnapshotEntry* find_near(size_t index, ISaveableSettingHost* owner,
      SaveableSettingBase* setting) const {
    if (index < count && entries[index].owner == owner && entries[index].setting == setting)
      return &entries[index];
    return find(owner, setting);
  }

  // Write the snapshot as "path=value" lines, paths relative to root (as sl_save_to_file writes
  // them from root), in tree order. Entries not under root are left out. False if a value can't
  // be written as text.
  bool write_lines(ISaveableSettingHost* root, SL_ChangeSetOutput output, void* context) const {
    if (!root || !output) return false;
    char prefix[SL_MAX_LABEL * 4] = "";
    return write_lines_under(root, prefix, output, context, 0);
  }

  // Build a snapshot from "path=value" lines (paths relative to root, as write_lines() writes them),
  // without touching the live settings. Lines whose setting isn't found under root in `scope`, or
  // can't be read, are skipped and counted in `skipped`.
  bool capture_text(ISaveableSettingHost* root, const char* const* lines, size_t line_count,
      sl_scope_t scope, size_t* skipped = nullptr) {
    clear();
    if (skipped) *skipped = 0;
    if (!root || (!lines && line_count)) return false;
    size_t needed_entries = 0;
    size_t needed_bytes = 0;
    unsigned char scratch[SL_MAX_LINE];
    char renamed[SL_MAX_LINE];
    for (size_t index = 0; index < line_count; ++index) {
      const char* line = sl_renamed_line(lines[index], renamed, sizeof(renamed));
      SL_ChangeBinding binding;
      const char* value = nullptr;
      SL_SnapshotValue parsed{scratch, sizeof(scratch), 0};
      if (
        !resolve_text_line(root, line, scope, binding, value)
        || !binding.setting->snapshot_from_text(value, parsed)
      ) {
        if (lines[index] && lines[index][0] && lines[index][0] != '#' && skipped) ++*skipped;
        continue;
      }
      ++needed_entries;
      needed_bytes += parsed.size;
    }
    if (needed_entries == 0) return true;
    const size_t entry_bytes = needed_entries * sizeof(SL_SnapshotEntry);
    block_owner_ = alloc_(entry_bytes + needed_bytes);
    if (!block_owner_) return false;
    block_ = block_owner_;
    entries = static_cast<SL_SnapshotEntry*>(block_owner_);
    unsigned char* data = reinterpret_cast<unsigned char*>(block_owner_) + entry_bytes;
    count = 0;
    for (size_t index = 0; index < line_count && count < needed_entries; ++index) {
      const char* line = sl_renamed_line(lines[index], renamed, sizeof(renamed));
      SL_ChangeBinding binding;
      const char* value = nullptr;
      if (!resolve_text_line(root, line, scope, binding, value)) continue;
      SL_SnapshotValue parsed{scratch, sizeof(scratch), 0};
      if (!binding.setting->snapshot_from_text(value, parsed)) continue;
      memcpy(data, scratch, parsed.size);
      entries[count] = {binding.owner, binding.setting, data, parsed.size};
      data += parsed.size;
      ++count;
    }
    return true;
  }

  // Do the live settings still hold the captured values? Only entries whose slot is registered in
  // `scope` are compared, e.g. to skip settings that change by themselves. No allocation.
  bool matches_live(sl_scope_t scope = SL_SCOPE_ALL) const {
    for (size_t index = 0; index < count; ++index) {
      const SL_SnapshotEntry& entry = entries[index];
      if (!entry.owner || !entry.setting) continue;
      sl_scope_t mask = 0;
      for (uint8_t slot = 0; slot < entry.owner->setting_count; ++slot) {
        if (entry.owner->settings[slot].setting == entry.setting) {
          mask = entry.owner->settings[slot].mask;
          break;
        }
      }
      if (!(mask & scope)) continue;
      const SL_SnapshotValue captured{entry.bytes, entry.size, entry.size};
      if (!entry.setting->snapshot_matches(captured)) return false;
    }
    return true;
  }

  // Capture the live values of the baseline's settings that no longer hold its values. The same
  // result as capture_host() then replace_with_diff(), but it only looks at the baseline's settings
  // instead of walking the whole tree, and allocates nothing if none have changed.
  bool capture_changed(const SL_SnapshotSet& baseline) {
    clear();
    size_t needed_entries = 0;
    size_t needed_bytes = 0;
    size_t first = 0;
    size_t last = 0;
    for (size_t index = 0; index < baseline.count; ++index) {
      const SL_SnapshotEntry& before = baseline.entries[index];
      const SL_SnapshotValue value{before.bytes, before.size, before.size};
      if (before.setting->snapshot_matches(value)) continue;
      const size_t size = before.setting->snapshot_size();
      if (!size) continue;
      if (needed_entries == 0) first = index;
      last = index;
      ++needed_entries;
      needed_bytes += size;
    }
    if (needed_entries == 0) return true;

    const size_t entry_bytes = needed_entries * sizeof(SL_SnapshotEntry);
    block_owner_ = alloc_(entry_bytes + needed_bytes);
    if (!block_owner_) return false;
    block_ = block_owner_;
    entries = static_cast<SL_SnapshotEntry*>(block_owner_);
    unsigned char* data = reinterpret_cast<unsigned char*>(block_owner_) + entry_bytes;
    size_t remaining = needed_bytes;
    for (size_t index = first; index <= last && count < needed_entries; ++index) {
      const SL_SnapshotEntry& before = baseline.entries[index];
      const SL_SnapshotValue value{before.bytes, before.size, before.size};
      if (before.setting->snapshot_matches(value)) continue;
      const size_t size = before.setting->snapshot_size();
      if (!size) continue;
      SL_SnapshotValue snapshot{data, size, 0};
      if (size > remaining || !before.setting->capture_snapshot(snapshot)) {
        clear();
        return false;
      }
      entries[count] = {before.owner, before.setting, data, snapshot.size};
      data += size;
      remaining -= size;
      ++count;
    }
    return true;
  }

  bool replace_with_diff(const SL_SnapshotSet& baseline, const SL_SnapshotSet& live) {
    clear();
    if (!live.count) return true;

    size_t changed_count = 0;
    size_t changed_bytes = 0;
    for (size_t index = 0; index < live.count; ++index) {
      const SL_SnapshotEntry& current = live.entries[index];
      const SL_SnapshotEntry* before = baseline.find_near(index, current.owner, current.setting);
      SL_SnapshotValue before_snapshot{before ? before->bytes : nullptr,
          before ? before->size : 0, before ? before->size : 0};
      SL_SnapshotValue live_snapshot{current.bytes, current.size, current.size};
      bool changed = !before || !current.setting->snapshot_values_equal(before_snapshot, live_snapshot);
      if (changed) {
        if (changed_count == SIZE_MAX || changed_bytes > SIZE_MAX - current.size) return false;
        ++changed_count;
        changed_bytes += current.size;
      }
    }
    if (!changed_count) return true;

    if (changed_count > SIZE_MAX / sizeof(SL_SnapshotEntry)) return false;
    const size_t entry_bytes = changed_count * sizeof(SL_SnapshotEntry);
    if (changed_bytes > SIZE_MAX - entry_bytes) return false;
    block_owner_ = alloc_(entry_bytes + changed_bytes);
    if (!block_owner_) return false;
    block_ = block_owner_;
    entries = static_cast<SL_SnapshotEntry*>(block_owner_);

    unsigned char* data = reinterpret_cast<unsigned char*>(block_owner_) + entry_bytes;
    count = 0;
    for (size_t index = 0; index < live.count; ++index) {
      const SL_SnapshotEntry& current = live.entries[index];
      const SL_SnapshotEntry* before = baseline.find_near(index, current.owner, current.setting);
      SL_SnapshotValue before_snapshot{before ? before->bytes : nullptr,
          before ? before->size : 0, before ? before->size : 0};
      SL_SnapshotValue live_snapshot{current.bytes, current.size, current.size};
      if (before && current.setting->snapshot_values_equal(before_snapshot, live_snapshot)) continue;
      entries[count] = current;
      entries[count].bytes = data;
      memcpy(data, current.bytes, current.size);
      data += current.size;
      ++count;
    }
    return true;
  }

  // Applies every value, or none: each is prepared (checked and converted) first, and only if all of
  // them prepare are they committed. Then on_after_load() runs once per owner, in order.
  bool apply_strict() {
    if (!count) return true;

    struct Prepared {
      ISaveableSettingHost* owner;
      SaveableSettingBase* setting;
      unsigned char* bytes;
      size_t size;
    };
    static constexpr size_t prepare_capacity = 512;
    const auto aligned = [](size_t size) -> size_t { return (size + 7u) & ~static_cast<size_t>(7u); };

    // First pass: check that every value prepares, and add up the space the prepared values need.
    // Preparing has no side effects, so nothing has changed if one fails.
    size_t data_bytes = 0;
    for (size_t index = 0; index < count; ++index) {
      SL_SnapshotEntry& entry = entries[index];
      unsigned char prepared_storage[prepare_capacity];
      SL_PreparedValue prepared{prepared_storage, sizeof(prepared_storage)};
      SL_SnapshotValue snapshot{entry.bytes, entry.size, entry.size};
      if (!entry.setting->prepare_snapshot_value(snapshot, prepared)) return false;
      data_bytes += aligned(prepared.size);
    }

    // One allocation for all of them. An allocation per value was most of the time a Session clip
    // launch took when the allocator is PSRAM's (about 16ms for a Euclidean lane).
    const size_t list_bytes = aligned(count * sizeof(Prepared));
    void* memory = alloc_(list_bytes + data_bytes);
    if (!memory) return false;
    Prepared* items = static_cast<Prepared*>(memory);
    unsigned char* data = static_cast<unsigned char*>(memory) + list_bytes;
    size_t remaining = data_bytes;

    // Second pass: prepare again, into the block (same capacity as the first pass).
    for (size_t index = 0; index < count; ++index) {
      SL_SnapshotEntry& entry = entries[index];
      size_t capacity = remaining;
      if (capacity > prepare_capacity) capacity = prepare_capacity;
      SL_PreparedValue prepared{data, capacity};
      SL_SnapshotValue snapshot{entry.bytes, entry.size, entry.size};
      if (!entry.setting->prepare_snapshot_value(snapshot, prepared)) {
        free_(memory);
        return false;
      }
      items[index] = Prepared{entry.owner, entry.setting, data, prepared.size};
      data += aligned(prepared.size);
      remaining -= aligned(prepared.size);
    }

    for (size_t index = 0; index < count; ++index)
      items[index].setting->commit_snapshot_value({items[index].bytes, items[index].size, items[index].size});

    // Once per owner. Entries come grouped by owner, so the earlier ones are only searched when the
    // owner changes.
    for (size_t index = 0; index < count; ++index) {
      ISaveableSettingHost* owner = items[index].owner;
      if (index > 0 && items[index - 1].owner == owner) continue;
      bool seen = false;
      for (size_t earlier = 0; earlier < index; ++earlier) {
        if (items[earlier].owner == owner) {
          seen = true;
          break;
        }
      }
      if (!seen) owner->on_after_load();
    }

    free_(memory);
    return true;
  }

  bool replace_with_transition(const SL_SnapshotSet& baseline,
      const SL_SnapshotSet* outgoing, const SL_SnapshotSet* incoming) {
    clear();

    size_t desired_count = 0;
    size_t desired_bytes = 0;
    if (incoming) {
      for (size_t index = 0; index < incoming->count; ++index) {
        ++desired_count;
        desired_bytes += incoming->entries[index].size;
      }
    }

    if (outgoing) {
      for (size_t index = 0; index < outgoing->count; ++index) {
        const SL_SnapshotEntry& old_entry = outgoing->entries[index];
        if (incoming && incoming->find(old_entry.owner, old_entry.setting)) continue;
        const SL_SnapshotEntry* base_entry = baseline.find(old_entry.owner, old_entry.setting);
        if (!base_entry) continue;
        ++desired_count;
        desired_bytes += base_entry->size;
      }
    }

    if (!desired_count) return true;
    const size_t entry_bytes = desired_count * sizeof(SL_SnapshotEntry);
    block_owner_ = alloc_(entry_bytes + desired_bytes);
    if (!block_owner_) return false;
    block_ = block_owner_;
    entries = static_cast<SL_SnapshotEntry*>(block_owner_);

    unsigned char* data = reinterpret_cast<unsigned char*>(block_owner_) + entry_bytes;
    count = 0;
    if (incoming) {
      for (size_t index = 0; index < incoming->count; ++index) {
        const SL_SnapshotEntry& selected = incoming->entries[index];
        entries[count] = selected;
        entries[count].bytes = data;
        memcpy(data, selected.bytes, selected.size);
        data += selected.size;
        ++count;
      }
    }
    if (outgoing) {
      for (size_t index = 0; index < outgoing->count; ++index) {
        const SL_SnapshotEntry& old_entry = outgoing->entries[index];
        if (incoming && incoming->find(old_entry.owner, old_entry.setting)) continue;
        const SL_SnapshotEntry* base_entry = baseline.find(old_entry.owner, old_entry.setting);
        if (!base_entry) continue;
        entries[count] = *base_entry;
        entries[count].bytes = data;
        memcpy(data, base_entry->bytes, base_entry->size);
        data += base_entry->size;
        ++count;
      }
    }
    return true;
  }

private:
  SL_ChangeSetAlloc alloc_;
  SL_ChangeSetFree free_;
  void* block_;
  void* block_owner_;

  bool write_lines_under(ISaveableSettingHost* host, const char* prefix,
      SL_ChangeSetOutput output, void* context, uint8_t depth) const {
    if (!host || depth >= 32) return false;
    bool ok = true;
    char text[SL_MAX_LINE];
    char line[SL_MAX_LINE];
    for (uint8_t index = 0; index < host->setting_count; ++index) {
      SaveableSettingBase* setting = host->settings[index].setting;
      const SL_SnapshotEntry* entry = find(host, setting);
      if (!entry) continue;
      const SL_SnapshotValue value{entry->bytes, entry->size, entry->size};
      if (!setting->snapshot_text(value, text, sizeof(text))) { ok = false; continue; }
      const char* equals = strchr(text, '=');
      const char* value_text = equals ? equals + 1 : text;
      if (prefix[0]) snprintf(line, sizeof(line), "%s~%s=%s", prefix, setting->label, value_text);
      else snprintf(line, sizeof(line), "%s=%s", setting->label, value_text);
      output(line, context);
    }
    for (uint8_t index = 0; index < host->child_count; ++index) {
      ISaveableSettingHost* child = host->children[index].host;
      if (!child) continue;
      char child_prefix[SL_MAX_LABEL * 4];
      if (prefix[0]) snprintf(child_prefix, sizeof(child_prefix), "%s~%s", prefix, child->get_path_segment());
      else snprintf(child_prefix, sizeof(child_prefix), "%s", child->get_path_segment());
      if (!write_lines_under(child, child_prefix, output, context, depth + 1)) ok = false;
    }
    return ok;
  }

  // "a~b~label=value": the setting it names under root, and where its value starts.
  static bool resolve_text_line(ISaveableSettingHost* root, const char* line, sl_scope_t scope,
      SL_ChangeBinding& binding, const char*& value) {
    if (!line || !*line || *line == '#') return false;
    const char* equals = strchr(line, '=');
    if (!equals || equals == line) return false;
    const size_t path_length = (size_t)(equals - line);
    if (path_length >= SL_MAX_LINE) return false;
    char path[SL_MAX_LINE];
    memcpy(path, line, path_length);
    path[path_length] = '\0';
    char* segments[32];
    int segment_count = 1;
    segments[0] = path;
    for (char* cursor = path; *cursor; ++cursor) {
      if (*cursor != '~') continue;
      *cursor = '\0';
      if (segment_count >= 32 || cursor[1] == '\0') return false;
      segments[segment_count++] = cursor + 1;
    }
    if (!root->resolve_change_binding(segments, segment_count, scope, binding)
        || !binding.owner || !binding.setting) return false;
    value = equals + 1;
    return true;
  }

  bool count_capture_entries(ISaveableSettingHost* root, sl_scope_t scope,
      SL_SnapshotFilter filter, void* filter_context,
      size_t& needed_entries, size_t& needed_bytes, uint8_t depth = 0) {
    if (!root || depth >= 32) return false;
    for (uint8_t index = 0; index < root->setting_count; ++index) {
      ISaveableSettingHost::SettingEntry& slot = root->settings[index];
      SaveableSettingBase* setting = slot.setting;
      if (!setting || !(slot.mask & scope) || (filter && !filter(setting, filter_context))) continue;
      const size_t size = setting->snapshot_size();
      if (!size) continue;
      if (needed_entries == SIZE_MAX || needed_bytes > SIZE_MAX - size) return false;
      ++needed_entries;
      needed_bytes += size;
    }
    for (uint8_t index = 0; index < root->child_count; ++index)
      if (!count_capture_entries(root->children[index].host, scope, filter,
          filter_context, needed_entries, needed_bytes, depth + 1)) return false;
    return true;
  }

  bool fill_capture_entries(ISaveableSettingHost* root, sl_scope_t scope,
      SL_SnapshotFilter filter, void* filter_context,
      unsigned char*& data, uint8_t depth = 0) {
    if (!root || depth >= 32) return false;
    for (uint8_t index = 0; index < root->setting_count; ++index) {
      ISaveableSettingHost::SettingEntry& slot = root->settings[index];
      SaveableSettingBase* setting = slot.setting;
      if (!setting || !(slot.mask & scope) || (filter && !filter(setting, filter_context))) continue;
      const size_t size = setting->snapshot_size();
      if (!size) continue;
      SL_SnapshotValue snapshot{data, size, 0};
      if (!setting->capture_snapshot(snapshot)) return false;
      entries[count] = {root, setting, data, snapshot.size};
      data += size;
      ++count;
    }
    for (uint8_t index = 0; index < root->child_count; ++index)
      if (!fill_capture_entries(root->children[index].host, scope, filter,
          filter_context, data, depth + 1)) return false;
    return true;
  }
};

struct SL_ChangePreview {
  size_t changed;
  size_t unchanged;
  size_t unresolved;
};

static inline void* sl_changeset_default_alloc(size_t size) { return malloc(size); }
static inline void sl_changeset_default_free(void* memory) { free(memory); }

class SL_ChangeSet {
  struct Entry {
    Entry* next;
    char* line;
    SL_ChangeBinding binding;
    bool resolved;
    bool applied;

    Entry() : next(nullptr), line(nullptr), resolved(false), applied(false) {}
  };

  Entry* head_;
  Entry* tail_;
  size_t count_;
  sl_scope_t scope_;
  SL_ChangeSetAlloc alloc_;
  SL_ChangeSetFree free_;
  ISaveableSettingHost* resolved_root_;
  bool stage_failed_;

  static const char* value_in_line(const char* line) {
    if (!line) return nullptr;
    const char* equals = strchr(line, '=');
    return equals ? equals + 1 : nullptr;
  }

  static bool same_key(const char* first, const char* second) {
    const char* first_equals = strchr(first, '=');
    const char* second_equals = strchr(second, '=');
    if (!first_equals || !second_equals) return false;
    const size_t length = static_cast<size_t>(first_equals - first);
    return length == static_cast<size_t>(second_equals - second)
        && strncmp(first, second, length) == 0;
  }

  static bool valid_line(const char* line) {
    const char* equals = strchr(line, '=');
    if (!equals || equals == line) return false;
    if (*line == '~' || equals[-1] == '~') return false;
    for (const char* cursor = line; cursor < equals; ++cursor)
      if (*cursor == '~' && cursor[1] == '~') return false;
    return true;
  }

  const Entry* find_key(const char* line) const {
    const Entry* match = nullptr;
    for (const Entry* entry = head_; entry; entry = entry->next)
      if (same_key(entry->line, line)) match = entry;
    return match;
  }

  bool resolve_entry(ISaveableSettingHost* root, Entry* entry) {
    if (entry->resolved) return entry->binding.owner != nullptr;
    entry->resolved = true;
    const char* equals = strchr(entry->line, '=');
    if (!equals) return false;
    size_t path_length = (size_t)(equals - entry->line);
    if (path_length == 0 || path_length >= SL_MAX_LINE) return false;
    char path[SL_MAX_LINE];
    memcpy(path, entry->line, path_length);
    path[path_length] = '\0';
    char* segments[32];
    int segment_count = 1;
    segments[0] = path;
    for (char* cursor = path; *cursor; ++cursor) {
      if (*cursor == '~') {
        *cursor = '\0';
        if (segment_count >= 32 || cursor[1] == '\0') return false;
        segments[segment_count++] = cursor + 1;
      }
    }
    if (segment_count > 1 && root->get_path_segment()[0]
        && strcmp(root->get_path_segment(), segments[0]) == 0) {
      ++segments[0];
      for (int i = 1; i < segment_count; ++i) segments[i - 1] = segments[i];
      --segment_count;
    }
    if (!root->resolve_change_binding(segments, segment_count, scope_, entry->binding)
        || !entry->binding.owner || (!entry->binding.setting
        && (!entry->binding.read_value || !entry->binding.write_value))) {
      entry->binding = SL_ChangeBinding();
      return false;
    }
    return true;
  }

  bool read_value(const SL_ChangeBinding& binding, char* output, size_t output_size) {
    if (binding.setting) {
      const char* line = binding.setting->get_line();
      const char* value = value_in_line(line);
      if (!value) return false;
      size_t length = strlen(value);
      if (length >= output_size) return false;
      memcpy(output, value, length + 1);
      return true;
    }
    return binding.read_value(binding.context, binding.token, output, output_size);
  }

  bool write_value(const SL_ChangeBinding& binding, const char* value) {
    if (binding.setting) return binding.setting->parse_key_value(binding.setting->label, value);
    return binding.write_value(binding.context, binding.token, value);
  }

  void remove_last() {
    if (!tail_) return;
    Entry* removed = tail_;
    if (head_ == tail_) {
      head_ = tail_ = nullptr;
    } else {
      Entry* previous = head_;
      while (previous->next != tail_) previous = previous->next;
      previous->next = nullptr;
      tail_ = previous;
    }
    free_(removed->line);
    removed->~Entry();
    free_(removed);
    --count_;
  }

  void reverse_entries() {
    Entry* previous = nullptr;
    Entry* current = head_;
    tail_ = head_;
    while (current) {
      Entry* next = current->next;
      current->next = previous;
      previous = current;
      current = next;
    }
    head_ = previous;
  }

  void reset_resolution(ISaveableSettingHost* root) {
    if (resolved_root_ == root) return;
    resolved_root_ = root;
    for (Entry* entry = head_; entry; entry = entry->next) {
      entry->binding = SL_ChangeBinding();
      entry->resolved = false;
      entry->applied = false;
    }
  }

  static void stage_tree_line(const char* line, void* context) {
    SL_ChangeSet* changes = static_cast<SL_ChangeSet*>(context);
    if (!changes->stage_line(line)) changes->stage_failed_ = true;
  }

public:
  explicit SL_ChangeSet(
    sl_scope_t scope = SL_SCOPE_ALL,
    SL_ChangeSetAlloc alloc = nullptr,
    SL_ChangeSetFree dealloc = nullptr
  ) : head_(nullptr), tail_(nullptr), count_(0), scope_(scope),
      alloc_(alloc && dealloc ? alloc : sl_changeset_default_alloc),
      free_(alloc && dealloc ? dealloc : sl_changeset_default_free),
      resolved_root_(nullptr), stage_failed_(false) {}

  SL_ChangeSet(const SL_ChangeSet&) = delete;
  SL_ChangeSet& operator=(const SL_ChangeSet&) = delete;

  ~SL_ChangeSet() { clear(); }

  size_t size() const { return count_; }
  sl_scope_t scope() const { return scope_; }

  const char* line_at(size_t index) const {
    Entry* entry = head_;
    while (entry && index--) entry = entry->next;
    return entry ? entry->line : nullptr;
  }

  void invalidate_resolution() {
    resolved_root_ = nullptr;
    for (Entry* entry = head_; entry; entry = entry->next) {
      entry->binding = SL_ChangeBinding();
      entry->resolved = entry->applied = false;
    }
  }

  void swap(SL_ChangeSet& other) {
    using std::swap;
    swap(head_, other.head_);
    swap(tail_, other.tail_);
    swap(count_, other.count_);
    swap(scope_, other.scope_);
    swap(alloc_, other.alloc_);
    swap(free_, other.free_);
    swap(resolved_root_, other.resolved_root_);
    swap(stage_failed_, other.stage_failed_);
  }

  // Replaces this set with current values that differ from baseline, excluding a filter if provided.
  bool replace_with_diff(const SL_ChangeSet& baseline, const SL_ChangeSet& current,
      SL_ChangeSetFilter eligible = nullptr, void* context = nullptr) {
    if (baseline.scope_ != scope_ || current.scope_ != scope_) return false;
    for (Entry* entry = baseline.head_; entry; entry = entry->next)
      if (!valid_line(entry->line)) return false;
    for (Entry* entry = current.head_; entry; entry = entry->next)
      if (!valid_line(entry->line)) return false;

    // One index entry per setting key avoids rescanning the baseline for every current line.
    struct DiffSlot { Entry* baseline; Entry* current; };
    size_t capacity = 1;
    while (capacity <= baseline.count_)
      capacity <<= 1;

    if (capacity > static_cast<size_t>(-1) / sizeof(DiffSlot))
      return false;

    DiffSlot* index = static_cast<DiffSlot*>(alloc_(capacity * sizeof(DiffSlot)));

    if (!index)
      return false;

    memset(index, 0, capacity * sizeof(DiffSlot));
    auto key_hash = [](const char* line) {
      uint32_t hash = 2166136261u;
      while (*line && *line != '=')
        hash = (hash ^ static_cast<uint8_t>(*line++)) * 16777619u;
      return hash;
    };
    auto find_slot = [&](const char* line) -> DiffSlot* {
      size_t slot = key_hash(line) & (capacity - 1);
      for (size_t probes = 0; probes < capacity; ++probes) {
        DiffSlot& candidate = index[slot];
        if (!candidate.baseline || same_key(candidate.baseline->line, line))
          return &candidate;
        slot = (slot + 1) & (capacity - 1);
      }
      return nullptr;
    };

    bool ok = true;
    // First pass: remember the baseline line for each key.
    for (Entry* entry = baseline.head_; entry; entry = entry->next) {
      DiffSlot* slot = find_slot(entry->line);
      if (!slot) { ok = false; break; }
      slot->baseline = entry;
    }
    // Second pass: locate current lines and apply the caller's eligibility filter.
    for (Entry* entry = current.head_; entry && ok; entry = entry->next) {
      DiffSlot* slot = find_slot(entry->line);
      const bool include = !eligible || eligible(entry->line, context);
      if (!slot || !slot->baseline) {
        if (include) ok = false;
        continue;
      }
      slot->current = include ? entry : nullptr;
    }

    // Final pass: stage only eligible keys whose live values changed.
    SL_ChangeSet staged(scope_, alloc_, free_);
    for (Entry* entry = current.head_; entry && ok; entry = entry->next) {
      if (eligible && !eligible(entry->line, context)) continue;
      DiffSlot* slot = find_slot(entry->line);
      if (slot && slot->current == entry
          && strcmp(value_in_line(entry->line), value_in_line(slot->baseline->line)) != 0
          && !staged.stage_line(entry->line)
      ) ok = false;
    }
    free_(index);
    if (!ok) return false;
    swap(staged);
    return true;
  }

  // Builds a baseline-to-incoming transition, restoring outgoing keys that the incoming Clip omits.
  bool replace_with_transition(
    const SL_ChangeSet& baseline,
    const SL_ChangeSet* outgoing,
    const SL_ChangeSet* incoming
  ) {
    if (
      baseline.scope_ != scope_
      || (outgoing && outgoing->scope_ != scope_)
      || (incoming && incoming->scope_ != scope_)
    ) return false;

    SL_ChangeSet staged(scope_, alloc_, free_);
    // Restoring a lane first or switching Clips omits incoming keys to leave baseline values behind.
    if (outgoing) {
      for (const Entry* entry = outgoing->head_; entry; entry = entry->next) {
        const Entry* original = baseline.find_key(entry->line);
        if (!valid_line(entry->line) || !original) return false;
        if ((!incoming || !incoming->find_key(entry->line)) && !staged.stage_line(original->line))
          return false;
      }
    }
    if (incoming) {
      for (const Entry* entry = incoming->head_; entry; entry = entry->next)
        if (!valid_line(entry->line) || !baseline.find_key(entry->line) || !staged.stage_line(entry->line))
          return false;
    }
    swap(staged);
    return true;
  }

  void clear() {
    Entry* entry = head_;
    while (entry) {
      Entry* next = entry->next;
      free_(entry->line);
      entry->~Entry();
      free_(entry);
      entry = next;
    }
    head_ = tail_ = nullptr;
    count_ = 0;
    resolved_root_ = nullptr;
    stage_failed_ = false;
  }

  bool stage_line(const char* line) {
    if (!line) return false;
    while (*line == ' ' || *line == '\t') ++line;
    if (!*line || *line == '#') return true;
    size_t length = strlen(line);
    while (length && (line[length - 1] == '\r' || line[length - 1] == '\n')) --length;
    if (!length || length >= SL_MAX_LINE) return false;
    void* entry_memory = alloc_(sizeof(Entry));
    if (!entry_memory) return false;
    Entry* entry = new (entry_memory) Entry();
    entry->line = static_cast<char*>(alloc_(length + 1));
    if (!entry->line) {
      entry->~Entry();
      free_(entry);
      return false;
    }
    memcpy(entry->line, line, length);
    entry->line[length] = '\0';
    if (tail_) tail_->next = entry;
    else head_ = entry;
    tail_ = entry;
    ++count_;
    resolved_root_ = nullptr;
    return true;
  }

  bool stage_buffer(const char* buffer) {
    if (!buffer) return false;
    bool ok = true;
    const char* line = buffer;
    while (*line) {
      const char* end = strchr(line, '\n');
      size_t length = end ? (size_t)(end - line) : strlen(line);
      if (length >= SL_MAX_LINE) return false;
      char copy[SL_MAX_LINE];
      memcpy(copy, line, length);
      copy[length] = '\0';
      if (!stage_line(copy)) ok = false;
      if (!end) break;
      line = end + 1;
    }
    return ok;
  }

  bool stage_file(const char* path);
  bool write_to_file(const char* path) const;

  bool stage_linkedlist(const LinkedList<String>& lines) {
    bool ok = true;
    char line[SL_MAX_LINE];
    for (size_t i = 0; i < lines.size(); ++i) {
      lines.get(i).toCharArray(line, sizeof(line));
      if (!stage_line(line)) ok = false;
    }
    return ok;
  }

  bool stage_tree(ISaveableSettingHost* root) {
    if (!root) return false;
    stage_failed_ = false;
    char prefix[1] = {0};
    root->save_recursive(prefix, 0, stage_tree_line, this, scope_);
    return !stage_failed_;
  }

  SL_ChangePreview preview(ISaveableSettingHost* root) {
    SL_ChangePreview result = {0, 0, 0};
    if (!root) {
      result.unresolved = count_;
      return result;
    }
    reset_resolution(root);
    for (Entry* entry = head_; entry; entry = entry->next) {
      const char* staged_value = value_in_line(entry->line);
      char current[SL_MAX_LINE];
      if (!staged_value || !resolve_entry(root, entry)
          || !read_value(entry->binding, current, sizeof(current))) {
        ++result.unresolved;
      } else if (strcmp(current, staged_value) == 0) {
        ++result.unchanged;
      } else {
        ++result.changed;
      }
    }
    return result;
  }

  bool apply(ISaveableSettingHost* root, SL_ChangeSet& undo) {
    return apply_internal(root, &undo, nullptr);
  }

  bool apply_best_effort(ISaveableSettingHost* root, SL_ChangeSet& undo, bool& undo_complete) {
    undo_complete = true;
    return apply_internal(root, &undo, &undo_complete);
  }

  bool apply_without_undo(ISaveableSettingHost* root) {
    return apply_internal(root, nullptr, nullptr);
  }

private:
  bool apply_internal(ISaveableSettingHost* root, SL_ChangeSet* undo, bool* undo_complete) {
    if (!root || undo == this) return false;
    if (undo) {
      undo->clear();
      undo->scope_ = scope_;
    }
    reset_resolution(root);
    bool ok = true;
    for (Entry* entry = head_; entry; entry = entry->next) {
      entry->applied = false;
      const char* staged_value = value_in_line(entry->line);
      char current[SL_MAX_LINE];
      if (!staged_value || !resolve_entry(root, entry)
          || !read_value(entry->binding, current, sizeof(current))) {
        ok = false;
        continue;
      }
      if (strcmp(current, staged_value) == 0) continue;
      bool undo_recorded = false;
      if (undo) {
        const char* equals = strchr(entry->line, '=');
        size_t path_length = (size_t)(equals - entry->line);
        char undo_line[SL_MAX_LINE];
        int written = snprintf(undo_line, sizeof(undo_line), "%.*s=%s",
            (int)path_length, entry->line, current);
        undo_recorded = written >= 0 && (size_t)written < sizeof(undo_line)
            && undo->stage_line(undo_line);
        if (!undo_recorded) {
          if (!undo_complete) {
            ok = false;
            continue;
          }
          *undo_complete = false;
        }
      }
      if (!write_value(entry->binding, staged_value)) {
        if (undo_recorded) undo->remove_last();
        ok = false;
        continue;
      }
      entry->applied = true;
    }
    if (undo) undo->reverse_entries();
    for (Entry* entry = head_; entry; entry = entry->next) {
      if (!entry->applied || !entry->binding.owner) continue;
      bool already_notified = false;
      for (Entry* previous = head_; previous != entry; previous = previous->next) {
        if (previous->applied && previous->binding.owner == entry->binding.owner) {
          already_notified = true;
          break;
        }
      }
      if (!already_notified) entry->binding.owner->on_after_load();
    }
    return ok;
  }

public:
  bool apply_strict(ISaveableSettingHost* root) {
    if (!root) return false;
    struct Prepared {
      Prepared* next;
      SL_ChangeBinding* binding;
      size_t size;
      unsigned char* bytes() { return reinterpret_cast<unsigned char*>(this + 1); }
    };
    Prepared* head = nullptr;
    Prepared** next = &head;
    bool ok = true;
    invalidate_resolution();
    reset_resolution(root);
    for (Entry* entry = head_; entry; entry = entry->next) {
      const char* value = value_in_line(entry->line);
      char current[SL_MAX_LINE];
      if (!valid_line(entry->line) || !resolve_entry(root, entry)
          || !read_value(entry->binding, current, sizeof(current))) {
        ok = false;
        break;
      }
      for (Entry* previous = head_; previous != entry; previous = previous->next) {
        if (same_key(previous->line, entry->line) || (entry->binding.setting
            && previous->binding.setting == entry->binding.setting)) {
          ok = false;
          break;
        }
      }
      if (!ok) break;
      if (strcmp(value, current) == 0) continue;
      unsigned char buffer[SL_MAX_LINE];
      SL_PreparedValue prepared{buffer, sizeof(buffer)};
      if (!entry->binding.setting || !entry->binding.setting->prepare_value(value, prepared)) {
        ok = false;
        break;
      }
      void* memory = alloc_(sizeof(Prepared) + prepared.size);
      if (!memory) {
        ok = false;
        break;
      }
      *next = new (memory) Prepared{nullptr, &entry->binding, prepared.size};
      memcpy((*next)->bytes(), prepared.bytes, prepared.size);
      next = &(*next)->next;
    }
    if (ok) {
      for (Prepared* item = head; item; item = item->next)
        item->binding->setting->commit_prepared_value({item->bytes(), item->size, item->size});
      for (Prepared* item = head; item; item = item->next) {
        Prepared* previous = head;
        while (previous != item && previous->binding->owner != item->binding->owner)
          previous = previous->next;
        if (previous == item) item->binding->owner->on_after_load();
      }
    }
    while (head) {
      Prepared* item = head;
      head = item->next;
      item->~Prepared();
      free_(item);
    }
    return ok;
  }

  void write_lines(SL_ChangeSetOutput output, void* context) const {
    if (!output) return;
    for (Entry* entry = head_; entry; entry = entry->next) output(entry->line, context);
  }

  bool write_to_linkedlist(LinkedList<String>& lines) const {
    for (Entry* entry = head_; entry; entry = entry->next) lines.add(String(entry->line));
    return true;
  }
};

// ---------------------------------------------------------------------------
// SHStorage<NCH, NSET> — inherit from this instead of ISaveableSettingHost.
// Provides inline storage for NCH children and NSET settings; injects pointers
// into ISaveableSettingHost so all virtual methods work without change.
// NCH=0 is legal (leaf nodes with no children).
//
// Uses VIRTUAL inheritance from ISaveableSettingHost so that a subclass can
// override the sizing by ALSO inheriting SHStorage<larger_NCH, larger_NSET>:
//
//   class Base    : public SHStorage<0, 6>  { ... };   // 6 settings when used directly
//   class Derived : public Base,
//                   public SHStorage<0, 14> { ... };   // 14 settings - overrides Base's 6
//
// The most-derived SHStorage constructor runs last and wins. The parent's inline
// arrays still exist in memory (unavoidable), so reserve this pattern for cases
// where the base is sometimes used directly with small sizing AND a subclass
// occasionally needs significantly more. For simple cases, just size the base
// class generously to cover all subclasses.
// ---------------------------------------------------------------------------
template<uint8_t NCH, uint8_t NSET>
struct SHStorage : virtual public ISaveableSettingHost {
  // GCC zero-size arrays (arm-none-eabi extension) are used when NCH=0;
  // children pointer is set to nullptr in that case.
  ChildEntry   _ch[NCH];   // zero-size when NCH=0; GCC extension, fine on RP2040
  SettingEntry _st[NSET];
  SHStorage() {
    children     = NCH > 0 ? _ch : nullptr;
    max_children = NCH;
    settings     = _st;
    max_settings = NSET;
  }
};

// Convenience aliases for common patterns
using SHLeaf    = SHStorage<0,  SL_MAX_SETTINGS>;  // no children, default settings
using SHNode    = SHStorage<SL_MAX_CHILDREN, SL_MAX_SETTINGS>; // full size (backwards compat)

// ---------------------------------------------------------------------------
// SHDynamic — heap-backed alternative to SHStorage; never silently drops
// registrations.  Arrays start small and double on each overflow.
//
// The tree is expected to be static after sl_setup_all() (true for all
// Arduino sketches), so there is no fragmentation concern: all allocations
// happen once during setup() and are never freed.
//
// Usage: inherit instead of SHStorage<NCH,NSET>:
//   class MyThing : public SHDynamic<4, 16> { ... };
//
// SHDynamic supports the same virtual-inheritance size-override pattern as
// SHStorage.  The most-derived SHDynamic<NCH,NSET> constructor runs last and
// its NCH/NSET values win (used as first-allocation sizes):
//   class Base    : virtual public SHDynamic<2, 8>  { ... };
//   class Derived : public Base, virtual public SHDynamic<8, 16> { ... };
//
// Implementation note: the grow logic and the virtual overrides live in a
// single non-templated SHDynamicBase.  SHDynamic<NCH,NSET> is a thin wrapper
// that only sets the initial-allocation sizes via its constructor.  This
// ensures exactly one override of register_child/register_setting exists in
// the vtable regardless of how many SHDynamic<X,Y> instantiations appear in
// the inheritance chain.
// ---------------------------------------------------------------------------

// Non-templated base: holds all the logic.  Do not inherit this directly;
// use SHDynamic<NCH,NSET> below.
struct SHDynamicBase : virtual public ISaveableSettingHost {
  // Initial allocation sizes, written by each SHDynamic<NCH,NSET> constructor.
  // The most-derived one runs last and wins.
  uint8_t _init_children = 4;
  uint8_t _init_settings = 8;

  ~SHDynamicBase() override {
    delete[] children;
    delete[] settings;
    children = nullptr;
    settings = nullptr;
  }

  void register_child(ISaveableSettingHost* child) override {
    if (!child) return;
    if (child_count >= max_children) _grow_children();
    children[child_count].host = child;
    child_count++;
  }

  bool register_setting(SaveableSettingBase* setting, sl_scope_t mask = SL_SCOPE_ALL, bool allow_replace = false) override {
    if (!setting || !setting->label || !setting->label[0]) return false;
    if (allow_replace) {
      if (replace_setting_by_label(setting->label, setting)) return true;
    }
    if (setting_count >= max_settings) _grow_settings();
    settings[setting_count].setting = setting;
    settings[setting_count].mask    = mask;
    ++setting_count;
    return true;
  }

private:
  void _grow_children() {
    uint8_t new_max = (max_children == 0) ? (_init_children > 0 ? _init_children : 4)
                    : (max_children <= 127 ? max_children * 2 : 255);
    ChildEntry* arr = new ChildEntry[new_max];
    if (children && child_count) memcpy(arr, children, child_count * sizeof(ChildEntry));
    delete[] children;
    children     = arr;
    max_children = new_max;
  }

  void _grow_settings() {
    uint8_t new_max = (max_settings == 0) ? (_init_settings > 0 ? _init_settings : 8)
                    : (max_settings <= 127 ? max_settings * 2 : 255);
    SettingEntry* arr = new SettingEntry[new_max];
    if (settings && setting_count) memcpy(arr, settings, setting_count * sizeof(SettingEntry));
    delete[] settings;
    settings     = arr;
    max_settings = new_max;
  }
};

// Templated wrapper: sets initial allocation sizes, then defers everything
// else to SHDynamicBase.  Inherit this in your classes.
template<uint8_t NCH, uint8_t NSET>
struct SHDynamic : virtual public SHDynamicBase {
  SHDynamic() {
    _init_children = NCH;
    _init_settings = NSET;
  }
};


extern ISaveableSettingHost* SL_ROOT;
static inline void sl_register_root(ISaveableSettingHost* r) { SL_ROOT = r; }

// Save the tree into a LinkedList<String>.  Each entry is one "path~key=value" line.
// Requires LinkedList.h to be already included (it is, via the saveloadlib.h header).
static inline void sl_save_to_linkedlist(ISaveableSettingHost* root, LinkedList<String>& out, sl_scope_t scope = SL_SCOPE_ALL) {
  if (!root) return;
  // Write version + scope header lines so the origin of the file is identifiable.
  // #saveloadlib_scope format: 0xNN:SYMBOLIC_NAMES  — hex mask before ':' for machine parsing,
  // symbolic names after ':' for human readability.
  out.add(String(F("#saveloadlib_version=" SL_LIB_VERSION)));
  out.add(String(F("#saveloadlib_format=" SL_FILE_FORMAT_VERSION_STR)));
  {
    char _scopehdr[80];
    snprintf(_scopehdr, sizeof(_scopehdr), "#saveloadlib_scope=0x%02X:%s", (unsigned)scope, sl_scope_to_string(scope));
    out.add(String(_scopehdr));
  }
  char prefix[2] = {0};
  root->save_recursive(prefix, 0,
    [](const char* line, void* ctx) {
      reinterpret_cast<LinkedList<String>*>(ctx)->add(String(line));
    }, &out, scope);
}

// Parser helpers
int sl_tokenise_inplace(char* left, char* segs[], int max_segs);
// Parse one key=value line and route it into the tree.
// scope: only slots whose mask intersects scope are applied; defaults to SL_SCOPE_ALL.
struct SL_FileReadReport;
struct SL_LegacyLoadContext;
using SL_FileLineCallback = bool (*)(char*, void*);
bool sl_parse_line_buffer(char* linebuf, sl_scope_t scope = SL_SCOPE_ALL);
bool sl_parse_line_buffer_into(ISaveableSettingHost* root, char* linebuf, sl_scope_t scope);
SL_FileReadReport sl_read_file_lines(const char* path, SL_FileLineCallback callback, void* context);

// File IO helpers.
// scope: limits which settings are visited; defaults to SL_SCOPE_ALL (all settings).
bool sl_load_from_file(const char* path, sl_scope_t scope = SL_SCOPE_ALL);

// Loading in two halves, so the file can be read early and applied later.
// sl_read_file_into_buffer: reads the whole file. False if it's missing, bigger
// than capacity, or reads short. Nothing is applied.
// sl_load_from_buffer_into: applies text read that way, exactly as
// sl_load_from_file_into() would apply the file. The buffer isn't changed.
bool sl_read_file_into_buffer(const char* path, char* buffer, size_t capacity, size_t& length);
bool sl_load_from_buffer_into(ISaveableSettingHost* root, const char* buffer, size_t length, sl_scope_t scope = SL_SCOPE_ALL);
bool sl_load_from_linkedlist(const char* path, const LinkedList<String>& lines, sl_scope_t scope = SL_SCOPE_ALL);
bool sl_load_from_file_into(ISaveableSettingHost* root, const char* path, sl_scope_t scope = SL_SCOPE_ALL);
struct SL_LoadReport {
  bool read_ok;
  size_t applied;
  size_t unchanged;
  size_t failed;
  size_t unresolved;
  bool bulk_read;
  bool owner_capacity_exceeded;
  bool opened;
};
struct SL_FileReadReport {
  bool opened;
  bool read_ok;
  bool bulk_read;
  bool callback_failed;
  size_t lines_read;
  size_t oversized_lines;
};
struct SL_LegacyLoadContext {
  ISaveableSettingHost* root;
  sl_scope_t scope;
};
struct SL_LoadOwnerSlot {
  ISaveableSettingHost* owner;
  SL_LoadOwnerSlot* next;
};

// Why a line in a best-effort load wasn't applied. Every one of these counts in
// SL_LoadReport::failed; UNRESOLVED ones also count in SL_LoadReport::unresolved.
// (Lines too long to read count in failed too, but aren't passed to the callback.)
enum class SL_LoadFailure : uint8_t {
  MALFORMED,        // no '=', or an empty path segment
  UNRESOLVED,       // no setting at that path, in the scope being loaded
  UNREADABLE,       // the setting's current value couldn't be read to compare with
  WORKSPACE_FULL,   // too many owners to notify after the load
  REJECTED,         // the setting didn't accept the value
};
const char* sl_load_failure_name(SL_LoadFailure reason);

// Optional: called for each line that wasn't applied, with the line as it was in the file.
typedef void (*SL_LoadFailureCallback)(const char* line, SL_LoadFailure reason, void* context);

SL_LoadReport sl_load_best_effort_from_file_into(
  ISaveableSettingHost* root,
  const char* path,
  sl_scope_t scope,
  SL_LoadOwnerSlot* owners,
  size_t owner_capacity,
  void (*before_apply)(void*) = nullptr,
  void* context = nullptr,
  SL_LoadFailureCallback on_failure = nullptr,
  void* failure_context = nullptr
);
bool sl_load_from_linkedlist_into(ISaveableSettingHost* root, const LinkedList<String>& lines, sl_scope_t scope = SL_SCOPE_ALL);
bool sl_save_to_file(ISaveableSettingHost* root, const char* path, sl_scope_t scope = SL_SCOPE_ALL);

// Longest path (including the ".tmp" suffix safe saves use) that saving and recovery handle.
#ifndef SL_MAX_PATH_FOR_TEMP
  #define SL_MAX_PATH_FOR_TEMP 128
#endif
// Last line of every saved file. Loading skips it like the other # header lines.
#define SL_SAVE_END_MARKER "#saveloadlib_end"

// Saves are written to "<path>.tmp" and renamed over <path> only once complete, so an
// interrupted save leaves the previous file intact. If a power cut lands between removing
// <path> and the rename, <path> is missing but "<path>.tmp" is complete: this renames it back.
// Loads call it automatically; returns true if it restored a file.
bool sl_recover_interrupted_save(const char* path);

// ---------------------------------------------------------------------------
// Optional bulk file-read buffer
// ---------------------------------------------------------------------------
// Register a pre-allocated buffer before calling sl_load_from_file().
// When set, the entire file is read in one shot and parsed in RAM —
// typically 3-5× faster than line-by-line SD streaming.
//
// The buffer can be anywhere (DTCM, EXTMEM, BSS).
// Size it to comfortably exceed your largest save file.
// Falls back to line-by-line streaming if the file doesn't fit.
//
// Example (Teensy EXTMEM — one large allocation):
//   EXTMEM static char sl_file_buf[65536];
//   sl_set_file_read_buffer(sl_file_buf, sizeof(sl_file_buf));
//
// Example (RP2350 — ordinary BSS):
//   static char sl_file_buf[32768];
//   sl_set_file_read_buffer(sl_file_buf, sizeof(sl_file_buf));
void sl_set_file_read_buffer(char* buf, size_t size);

// ---------------------------------------------------------------------------
// Multi-scope save/load helpers
// ---------------------------------------------------------------------------
// Maps one scope bit to a file path.  Build a small array and pass it to
// sl_save_all_scopes / sl_load_all_scopes.
struct SL_ScopeTarget {
  sl_scope_t  scope;   // e.g. SL_SCOPE_SYSTEM
  const char* path;    // e.g. "/save/system.txt"
};

// Save each scope to its configured file.
bool sl_save_all_scopes(ISaveableSettingHost* root, const SL_ScopeTarget* targets, uint8_t count);

// Load each scope from its configured file in the order provided.
// For predictable overrides, pass targets in canonical order: system, project, pattern.
bool sl_load_all_scopes(const SL_ScopeTarget* targets, uint8_t count);

// Recursively ensure seg_hash is set and call setup_saveable_settings on each node.
// This function does not modify child arrays beyond calling the virtual setup method.
static void sl_compute_hashes_recursive(ISaveableSettingHost* host) {
  if (!host) return;
  if (!host->path_segment) return;
  // If seg_hash is zero, compute it now. Allow user to precompute if desired.
  if (host->seg_hash == 0) host->seg_hash = sl_fnv1a_16(host->path_segment);
  for (uint8_t i = 0; i < host->child_count; ++i) {
    sl_compute_hashes_recursive(host->children[i].host);
  }
}

// Walk the tree and call setup_saveable_settings on each host.
// The order is parent first, then children, matching the inheritance pattern.
void sl_setup_all(ISaveableSettingHost* root);

// Walk the tree and call on_after_load() on every host.
// Called automatically by sl_load_from_file() and sl_load_from_linkedlist().
// May also be called manually after any direct settings mutation that needs
// the same post-load derived-state update.
void sl_notify_after_load(ISaveableSettingHost* root);

static inline void sl_register_and_setup_root(ISaveableSettingHost* r) {
  sl_register_root(r);
  sl_setup_all(r);
}


// ---------------------------------------------------------------------------
// Tree statistics
// ---------------------------------------------------------------------------
struct SL_TreeCounts {
  uint16_t nodes;     // total ISaveableSettingHost objects in tree
  uint16_t settings;  // total registered settings across all nodes
  uint32_t bytes;     // estimated memory: node structs + inline arrays + heap-allocated settings
};

extern SL_TreeCounts sl_cached_tree_counts;  // last computed result (SL_SCOPE_ALL only)
extern bool          sl_tree_counts_valid;   // false after any sl_setup_all call

// Walk the tree and count nodes + settings.
// scope: when SL_SCOPE_ALL the result is cached (pass force=true to re-walk).
//        when a specific scope mask is given the walk is always fresh (not cached),
//        and only settings whose mask intersects scope are counted in .settings and
//        their heap bytes in .bytes; .nodes counts every traversed node regardless.
SL_TreeCounts sl_count_tree(ISaveableSettingHost* root, bool force = false, sl_scope_t scope = SL_SCOPE_ALL);

// ---------------------------------------------------------------------------
// Tree validation
// ---------------------------------------------------------------------------
// Walk every node and warn about any SHStorage node that is at capacity
// (setting_count == max_settings or child_count == max_children).
// A node at capacity after sl_setup_all() silently dropped any further
// register_setting()/register_child() calls — this function makes that visible.
// SHDynamic nodes are never at capacity, so they will never trigger a warning.
//
// Prints one warning line per saturated node; prints an "OK" line if clean.
// Returns true if no issues found, false if any warnings were emitted.
//
// Recommended usage at the end of setup():
//   sl_validate_tree(SL_ROOT, Serial);
bool sl_validate_tree(ISaveableSettingHost* root, Print& out);

// Print the whole tree to an Arduino Print object (Serial, etc.)
void sl_print_tree_to_print(ISaveableSettingHost* root, Print& out, uint8_t max_depth = 8, sl_scope_t scope = SL_SCOPE_ALL);

// Walk the tree and call a callback for each printed line
void sl_print_tree_with_callback(ISaveableSettingHost* root, SL_PrintCallback cb, void* user_ctx = nullptr, uint8_t max_depth = 8, sl_scope_t scope = SL_SCOPE_ALL);

void debug_print_file(const char *filename);


#include "functional-vlpp.h"
using SL_PrintLambda = vl::Func<void(const char*)>;

void sl_print_tree_with_lambda(ISaveableSettingHost* root, SL_PrintLambda lambda, uint8_t max_depth = 8, sl_scope_t scope = SL_SCOPE_ALL);

// #include "functional-vlpp.h"
// using SL_PrintLambda = vl::Func<void(const char* line, void* user_ctx)>;
// void sl_print_tree_with_lambda(ISaveableSettingHost* root, SL_PrintLambda lambda, void* user_ctx = nullptr, uint8_t max_depth = 8);