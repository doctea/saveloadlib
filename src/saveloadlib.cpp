// saveloadlib.cpp

#if defined(ENABLE_SD) || defined(ENABLE_LITTLEFS)

#include "shared_debug.h"
#include "saveloadlib.h"

const char *warning_label = " - WARNING: no target nor getter func!";

ISaveableSettingHost* SL_ROOT = nullptr;  // single definition; extern-declared in saveloadlib.h

SL_ArenaBase* sl_setting_arena = nullptr;  // global arena for SaveableSettingBase::operator new

// Move intern pools to EXTMEM (PSRAM) on Teensy 4.x to free RAM1 stack space.
// Labels/segments are written once at startup then read-only; PSRAM cached
// access is fine.  Falls back to RAM1 on platforms without EXTMEM.
#ifdef EXTMEM
EXTMEM char sl_seg_pool[SL_SEG_POOL_SIZE];    // intern pool for path_segment strings
EXTMEM char sl_label_pool[SL_LABEL_POOL_SIZE];  // intern pool for setting label strings
#else
char     sl_seg_pool[SL_SEG_POOL_SIZE];    // intern pool for path_segment strings
char     sl_label_pool[SL_LABEL_POOL_SIZE];  // intern pool for setting label strings
#endif
uint16_t sl_seg_pool_used = 0;
uint16_t sl_label_pool_used = 0;

// ---------------------------------------------------------------------------
// Optional bulk file-read buffer
// ---------------------------------------------------------------------------
// When registered via sl_set_file_read_buffer(), sl_load_from_file() reads
// the whole file in one shot then parses line-by-line entirely in RAM.
// This avoids repeated SD readBytesUntil() calls, each of which carries
// card-latency overhead.  Typically 3-5× faster on FAT SD for medium files.
//
// The buffer need not be in fast RAM — even an EXTMEM buffer is fine because
// sequential reads from a flat RAM region are far cheaper than SD I/O.
// If the file is larger than the buffer, or no buffer is registered, the
// original line-by-line streaming path is used transparently.
static char*  sl_file_read_buf      = nullptr;
static size_t sl_file_read_buf_size = 0;

void sl_set_file_read_buffer(char* buf, size_t size) {
  sl_file_read_buf      = buf;
  sl_file_read_buf_size = size;
}

char linebuf[SL_MAX_LINE];  // shared buffer for constructing lines to save

SL_TreeCounts sl_cached_tree_counts = {0, 0, 0};
bool          sl_tree_counts_valid  = false;

static SL_TreeCounts sl_count_tree_recursive(ISaveableSettingHost* root, sl_scope_t scope) {
  SL_TreeCounts c = {0, 0, 0};
  if (!root) return c;
  c.nodes = 1;
  // node struct itself + inline child/setting arrays inside SHStorage (always present)
  c.bytes = (uint32_t)sizeof(ISaveableSettingHost)
          + (uint32_t)root->max_children * sizeof(ISaveableSettingHost::ChildEntry)
          + (uint32_t)root->max_settings  * sizeof(ISaveableSettingHost::SettingEntry);
  // count and size only settings that match the scope mask
  for (uint8_t i = 0; i < root->setting_count; ++i) {
    if (!(root->settings[i].mask & scope)) continue;
    ++c.settings;
    c.bytes += (uint32_t)root->settings[i].setting->heap_size();
  }
  for (uint8_t i = 0; i < root->child_count; ++i) {
    SL_TreeCounts child = sl_count_tree_recursive(root->children[i].host, scope);
    c.nodes    += child.nodes;
    c.settings += child.settings;
    c.bytes    += child.bytes;
  }
  return c;
}

SL_TreeCounts sl_count_tree(ISaveableSettingHost* root, bool force, sl_scope_t scope) {
  // Cache is only maintained for the full-tree (SL_SCOPE_ALL) query.
  if (scope == SL_SCOPE_ALL) {
    if (!force && sl_tree_counts_valid)
      return sl_cached_tree_counts;
    sl_cached_tree_counts = sl_count_tree_recursive(root, SL_SCOPE_ALL);
    sl_tree_counts_valid  = true;
    return sl_cached_tree_counts;
  }
  // Scoped query: always fresh, not cached.
  return sl_count_tree_recursive(root, scope);
}

int sl_tokenise_inplace(char* left, char* segs[], int max_segs) {
  int count = 0;
  char* p = left;
  if (*p == '\0') return 0;
  segs[count++] = p;
  while (*p && count < max_segs) {
    if (*p == '~') { *p = '\0'; if (*(p+1) != '\0') segs[count++] = p+1; }
    ++p;
  }
  return count;
}

static bool sl_parse_line_buffer_into(ISaveableSettingHost* root, char* linebuf, sl_scope_t scope) {
  if (!root)
    return false;

  size_t L = strlen(linebuf);

  // strip trailing newlines just in case
  while (L && (linebuf[L-1] == '\n' || linebuf[L-1] == '\r')) 
    linebuf[--L] = '\0';

  // skip blank lines and comment lines (e.g. version headers written by sl_save_to_file)
  if (L == 0 || linebuf[0] == '#')
    return false;

  // find '=' to split at; return if not found
  char* eq = strchr(linebuf, '=');
  if (!eq) 
    return false;

  // split in place and set pointers
  *eq = '\0';
  char* left = linebuf;
  char* value = eq + 1;

  const int MAX_SEGS = 32;
  static char* segs[MAX_SEGS];
  int seg_count = sl_tokenise_inplace(left, segs, MAX_SEGS);
  if (seg_count <= 0) return false;
  
  if (seg_count > 1 && root->path_segment && strcmp(root->path_segment, segs[0]) == 0) {
    return root->load_line(segs + 1, seg_count - 1, value, scope);
  } else {
    return root->load_line(segs, seg_count, value, scope);
  }
}

bool sl_parse_line_buffer(char* linebuf, sl_scope_t scope) {
  return sl_parse_line_buffer_into(SL_ROOT, linebuf, scope);
}

// Arduino SD/LittleFS streaming loader.
// scope: only settings whose mask intersects scope are applied.
bool sl_load_from_file_into(ISaveableSettingHost* root, const char* path, sl_scope_t scope) {
  if (!root || !path) return false;
  char linebuf[SL_MAX_LINE];
#if defined(ENABLE_SD)
  File f = SD.open(path, FILE_READ);
#elif defined(ENABLE_LITTLEFS)
  File f = LittleFS.open(path, "r");
#else
  return false;
#endif
  if (!f) return false;

  // --- Bulk-read path ---
  // Use when a pre-allocated buffer is registered and the file fits inside it.
  // Reads the entire file in one call, then parses purely in RAM.
  if (sl_file_read_buf && sl_file_read_buf_size > 0) {
    size_t file_size = (size_t)f.size();
    if (file_size > 0 && file_size < sl_file_read_buf_size) {
      //Serial.printf("sl_load_from_file: reading whole file of size %lu into buffer...\n", file_size);
      size_t got = f.read((uint8_t*)sl_file_read_buf, file_size);
      f.close();
      sl_file_read_buf[got] = '\0';

      // Walk the flat buffer, splitting on '\n' in-place.
      char* p   = sl_file_read_buf;
      char* end = sl_file_read_buf + got;
      while (p < end) {
        char* nl = (char*)memchr(p, '\n', end - p);
        size_t len = nl ? (size_t)(nl - p) : (size_t)(end - p);
        if (len > 0 && len < SL_MAX_LINE) {
          memcpy(linebuf, p, len);
          linebuf[len] = '\0';
          sl_parse_line_buffer_into(root, linebuf, scope);
        }
        p = nl ? nl + 1 : end;
      }
      sl_notify_after_load(root);
      return true;
    }
    // File too large for buffer — fall through to streaming path.
  }

  //Serial.printf("sl_load_from_file: file size %lu exceeds buffer size %lu, falling back to streaming path...\n", (uint32_t)f.size(), (uint32_t)sl_file_read_buf_size);

  // --- Streaming fallback (line-by-line) ---
  while (f.available()) {
    size_t n = f.readBytesUntil('\n', linebuf, sizeof(linebuf) - 1);
    linebuf[n] = '\0';
    sl_parse_line_buffer_into(root, linebuf, scope);
  }
  f.close();
  sl_notify_after_load(root);
  return true;
}

bool sl_load_from_file(const char* path, sl_scope_t scope) {
  return sl_load_from_file_into(SL_ROOT, path, scope);
}

// LinkedList<String> loader (for testing with in-memory data, or from other sources like Serial)
bool sl_load_from_linkedlist_into(ISaveableSettingHost* root, const LinkedList<String>& lines, sl_scope_t scope) {
  if (!root) return false;
  char linebuf[SL_MAX_LINE];
  for (size_t i = 0; i < lines.size(); i++) {
    String line = lines.get(i);
    line.toCharArray(linebuf, sizeof(linebuf));
    sl_parse_line_buffer_into(root, linebuf, scope);
  }
  sl_notify_after_load(root);
  return true;
}

bool sl_load_from_linkedlist(const char* path, const LinkedList<String>& lines, sl_scope_t scope) {
  return sl_load_from_linkedlist_into(SL_ROOT, lines, scope);
}

bool SL_ChangeSet::stage_file(const char* path) {
  if (!path) return false;
#if defined(ENABLE_SD)
  File f = SD.open(path, FILE_READ);
#elif defined(ENABLE_LITTLEFS)
  File f = LittleFS.open(path, "r");
#else
  return false;
#endif
  if (!f) return false;

  if (sl_file_read_buf && sl_file_read_buf_size > 0) {
    size_t file_size = (size_t)f.size();
    if (file_size > 0 && file_size < sl_file_read_buf_size) {
      size_t got = f.read((uint8_t*)sl_file_read_buf, file_size);
      f.close();
      if (got != file_size) return false;
      sl_file_read_buf[got] = '\0';
      return stage_buffer(sl_file_read_buf);
    }
  }

  char file_line[SL_MAX_LINE];
  bool ok = true;
  while (f.available()) {
    size_t length = f.readBytesUntil('\n', file_line, sizeof(file_line) - 1);
    if (length == sizeof(file_line) - 1 && f.available()) {
      f.close();
      return false;
    }
    file_line[length] = '\0';
    if (!stage_line(file_line)) ok = false;
  }
  f.close();
  return ok;
}

bool SL_ChangeSet::write_to_file(const char* path) const {
  if (!path) return false;
#if defined(ENABLE_SD)
  SD.remove(path);
  File f = SD.open(path, FILE_WRITE);
#elif defined(ENABLE_LITTLEFS)
  File f = LittleFS.open(path, "w");
#else
  return false;
#endif
  if (!f) return false;
  char header[128];
  snprintf(header, sizeof(header), "#saveloadlib_version=" SL_LIB_VERSION);
  if (f.println(header) == 0) { f.close(); return false; }
  snprintf(header, sizeof(header), "#saveloadlib_format=" SL_FILE_FORMAT_VERSION_STR);
  if (f.println(header) == 0) { f.close(); return false; }
  snprintf(header, sizeof(header), "#saveloadlib_scope=0x%02X:%s",
      (unsigned)scope_, sl_scope_to_string(scope_));
  if (f.println(header) == 0) { f.close(); return false; }
  for (Entry* entry = head_; entry; entry = entry->next) {
    if (f.println(entry->line) == 0) { f.close(); return false; }
  }
  f.close();
  return true;
}

// File writer helper
struct FileWriter {
  File f;
  bool begin(const char* path) {
#if defined(ENABLE_SD)
    f = SD.open(path, FILE_WRITE);
#elif defined(ENABLE_LITTLEFS)
    f = LittleFS.open(path, "w");
#else
    return false;
#endif
    return (bool)f;
  }
  void writeLine(const char* line) { if (f) f.println(line); }
  void end() { if (f) f.close(); }
} globalFileWriter;

static void sl_file_output_cb(const char* line) { globalFileWriter.writeLine(line); }

// Save the tree to a file.
// scope: only settings whose mask intersects scope are written.
bool sl_save_to_file(ISaveableSettingHost* root, const char* path, sl_scope_t scope) {
  if (!root) return false;
  if (!globalFileWriter.begin(path)) return false;
  // Write version + scope header lines at the top so the file's origin is identifiable.
  // #saveloadlib_scope format: 0xNN:SYMBOLIC_NAMES  — hex mask before ':' for machine parsing,
  // symbolic names after ':' for human readability.
  char verhdr[128];
  snprintf(verhdr, sizeof(verhdr), "#saveloadlib_version=" SL_LIB_VERSION);
  globalFileWriter.writeLine(verhdr);
  snprintf(verhdr, sizeof(verhdr), "#saveloadlib_format=" SL_FILE_FORMAT_VERSION_STR);
  globalFileWriter.writeLine(verhdr);
  snprintf(verhdr, sizeof(verhdr), "#saveloadlib_scope=0x%02X:%s", (unsigned)scope, sl_scope_to_string(scope));
  globalFileWriter.writeLine(verhdr);
  char prefix[1] = {0};
  //Serial.printf("Saving to '%s' with scope mask 0x%02X... starting at %s\n", path, scope, root->path_segment);
  root->save_recursive(prefix, 0, sl_file_output_cb, scope);
  globalFileWriter.end();
  return true;
}

// Save each scope to its configured file.
bool sl_save_all_scopes(ISaveableSettingHost* root, const SL_ScopeTarget* targets, uint8_t count) {
  if (!root || !targets) return false;
  bool ok = true;
  for (uint8_t i = 0; i < count; ++i)
    ok &= sl_save_to_file(root, targets[i].path, targets[i].scope);
  return ok;
}

// Load each scope from its configured file in the order provided.
// Canonical order: system → project → pattern (later loads override earlier ones).
bool sl_load_all_scopes(const SL_ScopeTarget* targets, uint8_t count) {
  if (!targets) return false;
  bool ok = true;
  for (uint8_t i = 0; i < count; ++i)
    ok &= sl_load_from_file(targets[i].path, targets[i].scope);
  return ok;
}

void sl_notify_after_load(ISaveableSettingHost* root) {
  if (!root) return;
  root->on_after_load();
  for (uint8_t i = 0; i < root->child_count; ++i) {
    // TODO: maybe we only want to call on_after_load() for children that actually had settings loaded into them?  
    //      This would require tracking which children were affected during the load pass, which is more complex.
    //      For now, we call on_after_load() for all children regardless of whether they were affected, to ensure any derived state is updated.
    //      maybe we could add a flag to ISaveableSettingHost to indicate whether it was affected by the load, and only call on_after_load() for those that were; 
    //      or pass the flag into the target so it can decide what to do.
    if (root->children[i].host)
      sl_notify_after_load(root->children[i].host);
  }
}

void sl_setup_all(ISaveableSettingHost* root) {
  if (!root) return;
  sl_tree_counts_valid = false;  // tree is changing; invalidate cache
  if (root->saveable_settings_setup) return;   // guard: don't call twice
  
  root->setup_saveable_settings();

  // NOTE: sl_compute_hashes_recursive is NOT called here.
  //   - Setting hashes are computed inside register_setting() already.
  //   - Child seg+hash are refreshed in the loop below via get_path_segment()
  //     before each recursive sl_setup_all call, which is the right moment
  //     (after virtual dispatch is safe and segment is final).
  //   - Calling it here would redundantly walk the whole subtree O(n*depth)
  //     times before children have even run setup_saveable_settings().

  // Use a simple stackless recursion; depth is expected to be small.
  for (uint8_t i = 0; i < root->child_count; ++i) {
    ISaveableSettingHost* child = root->children[i].host;
    if (child) {
      // Refresh seg_hash and path_segment field via virtual dispatch before recursing.
      // get_path_segment() may return a virtual value (e.g. get_label()) that wasn't
      // available at register_child() time; objects are fully constructed here so
      // virtual dispatch is safe.  We also intern the result so path_segment field
      // stays in sync with the virtual getter.
      //Serial.printf("sl_setup_all setting up child %u of '%s' with path segment '%s', has free ram %u...\n", (unsigned)i, root->path_segment ? root->path_segment : "root", child->get_path_segment(), rp2040.getFreeHeap());
      const char* seg = child->get_path_segment();
      child->path_segment = sl_seg_intern(seg);
      child->seg_hash = sl_fnv1a_16(child->path_segment);
      sl_setup_all(child);
    }
  }

  root->saveable_settings_setup = true;
}


/* helpers to output tree */

// Internal helper: append segment to prefix into dest buffer
static void sl_build_prefix(char* dest, size_t dest_size, const char* prefix, const char* seg) {
  if (!seg || seg[0] == '\0') {
    if (prefix && prefix[0]) {
      if (dest != prefix) strncpy(dest, prefix, dest_size);
      // dest == prefix: already contains the right value, nothing to do
    } else dest[0] = '\0';
    return;
  }
  if (!prefix || prefix[0] == '\0') {
    strncpy(dest, seg, dest_size);
    dest[dest_size - 1] = '\0';
  } else if (dest == prefix) {
    // In-place append "~seg" — prefix content is already in dest, just extend it.
    size_t plen = strlen(dest);
    size_t slen = strlen(seg);
    if (plen + 1 + slen < dest_size) {
      dest[plen] = '~';
      memcpy(dest + plen + 1, seg, slen + 1);
    } else {
      dest[dest_size - 1] = '\0'; // truncate silently
    }
  } else {
    // prefix~seg
    snprintf(dest, dest_size, "%s~%s", prefix, seg);
  }
}

// Internal recursive walker that emits lines via callback.
//
// Uses a path-accumulator (sl_path_buf / path_len) instead of passing a
// prefix string by pointer.  Each frame appends "~seg" to the global buffer
// on entry and truncates back to path_len on exit, like a string-stack.
// This avoids all aliasing between the incoming prefix pointer and any
// locally-built buffer: sl_path_buf is only ever appended to, and the old
// length is restored on return so sibling children get a clean prefix.
//
// linebuf is still static: it is written and consumed (via cb) before any
// recursive call, so it is safe to share across depth levels.
static char sl_path_buf[SL_MAX_LINE * 2];  // deep path accumulator
static char sl_linebuf_print[SL_MAX_LINE]; // print line assembly buffer

static void sl_print_recursive(ISaveableSettingHost* host, size_t path_len,
                                SL_PrintCallback cb, void* ctx,
                                uint8_t depth, uint8_t max_depth,
                                sl_scope_t scope = SL_SCOPE_ALL) {
  if (!host) return;

  if (depth > max_depth) {
    if (cb) {
      snprintf(sl_linebuf_print, SL_MAX_LINE, "%.*s... (max depth %u reached in %s)",
               (int)path_len, sl_path_buf, (unsigned)max_depth,
               host->path_segment ? host->path_segment : "unknown");
      cb(sl_linebuf_print, ctx);
    }
    return;
  }

  // ----- Append this node's segment to the path accumulator -----
  size_t old_len = path_len;
  const char* seg = (host->path_segment && host->path_segment[0]) ? host->path_segment : nullptr;
  if (seg) {
    size_t seg_len = strlen(seg);
    size_t buf_size = sizeof(sl_path_buf);
    if (path_len == 0) {
      // root level: just copy segment
      if (seg_len < buf_size) {
        memcpy(sl_path_buf, seg, seg_len);
        path_len = seg_len;
        sl_path_buf[path_len] = '\0';
      }
    } else {
      // append "~seg"
      if (path_len + 1 + seg_len < buf_size) {
        sl_path_buf[path_len] = '~';
        memcpy(sl_path_buf + path_len + 1, seg, seg_len);
        path_len += 1 + seg_len;
        sl_path_buf[path_len] = '\0';
      }
    }
  }
  // sl_path_buf[0..path_len) now holds the full path of this node

  // Print host header line
  if (path_len)
    snprintf(sl_linebuf_print, SL_MAX_LINE, "%.*s:", (int)path_len, sl_path_buf);
  else
    snprintf(sl_linebuf_print, SL_MAX_LINE, "root:");
  if (cb) cb(sl_linebuf_print, ctx);

  // Emit settings for this node
  for (uint8_t i = 0; i < host->setting_count; ++i) {
    if (!(host->settings[i].mask & scope)) continue;
    SaveableSettingBase* s = host->settings[i].setting;
    if (!s) continue;
    const char* kv = s->get_line();
    const char* eq = strchr(kv, '=');
    const char* val = eq ? eq + 1 : "";
    if (path_len)
      snprintf(sl_linebuf_print, SL_MAX_LINE, "%.*s~%s=%s", (int)path_len, sl_path_buf, s->label, val);
    else
      snprintf(sl_linebuf_print, SL_MAX_LINE, "%s=%s", s->label, val);
    if (cb) cb(sl_linebuf_print, ctx);
  }

  // Dynamic entries (e.g. routing connections).
  // sl_path_buf is stable here — no recursive call has happened yet.
  sl_path_buf[path_len] = '\0';
  host->print_dynamic_entries(sl_path_buf, cb, ctx, scope);

  // Recurse into children.
  // Before each child we restore sl_path_buf to our own path_len so every
  // sibling gets the same clean prefix.
  for (uint8_t c = 0; c < host->child_count; ++c) {
    ISaveableSettingHost* child = host->children[c].host;
    if (!child) continue;
    sl_path_buf[path_len] = '\0';  // restore for this child
    sl_print_recursive(child, path_len, cb, ctx, depth + 1, max_depth, scope);
  }

  // Restore accumulator for our caller (sibling iteration above us).
  sl_path_buf[old_len] = '\0';
}

// Public: print to Arduino Print (Serial)
void sl_print_tree_to_print(ISaveableSettingHost* root, Print& out, uint8_t max_depth, sl_scope_t scope) {
  if (!root) return;
  // NOTE: no flush() calls here at all (not per-line, not at end).
  // On RP2040/TinyUSB, flush() calls tud_task() which dispatches all USB events
  // (MIDI RX, CDC RX etc.) — dangerous during setup() and expensive at any time.
  // This function is often called from within ATOMIC()/critical sections where
  // flushing with interrupts disabled would deadlock.  Callers flush as needed.
  auto write_cb = [](const char* line, void* ctx) {
    reinterpret_cast<Print*>(ctx)->println(line);
  };
  sl_path_buf[0] = '\0';
  sl_print_recursive(root, 0, write_cb, &out, 0, max_depth, scope);
}

// Public: print with user callback
void sl_print_tree_with_callback(ISaveableSettingHost* root, SL_PrintCallback cb, void* user_ctx, uint8_t max_depth, sl_scope_t scope) {
  if (!root || !cb) return;
  sl_path_buf[0] = '\0';
  sl_print_recursive(root, 0, cb, user_ctx, 0, max_depth, scope);
}

// Public: print with vl::Func lambda (no user_ctx needed - lambda captures its own state)
void sl_print_tree_with_lambda(ISaveableSettingHost* root, SL_PrintLambda lambda, uint8_t max_depth, sl_scope_t scope) {
  if (!root) return;
  // bridge: store lambda pointer in ctx, invoke via plain callback
  auto bridge_cb = [](const char* line, void* ctx) {
    (*reinterpret_cast<SL_PrintLambda*>(ctx))(line);
  };
  sl_path_buf[0] = '\0';
  sl_print_recursive(root, 0, bridge_cb, &lambda, 0, max_depth, scope);
}

// ---------------------------------------------------------------------------
// Tree validation
// ---------------------------------------------------------------------------
static bool sl_validate_tree_recursive(ISaveableSettingHost* host, Print& out, uint8_t depth) {
  if (!host) return true;
  bool ok = true;
  const char* seg = (host->path_segment && host->path_segment[0]) ? host->path_segment : "(root)";

  Serial_printf("SL_VALIDATE: checking node at depth %u named '%s'...\n", depth, seg);

  if (!host->path_segment || host->path_segment[0] == '\0') {
    out.printf("SL_VALIDATE WARNING [depth %u] @unknown: empty path segment - this node will be inaccessible via saveloadlib and won't be saved/loaded\n", depth);
    ok = false;
  } else if (strchr(host->path_segment, '~')) {
    out.printf("SL_VALIDATE WARNING [depth %u] '%s': path segment contains invalid character '~' - this node will be inaccessible via saveloadlib and won't be saved/loaded\n", depth, seg);
    ok = false;
  }
  if (host->max_settings > 0 && host->setting_count >= host->max_settings) {
    out.printf("SL_VALIDATE WARNING [depth %u] '%s': settings at capacity (%u/%u)"
               " - any excess register_setting() calls were silently dropped\n",
               depth, seg, host->setting_count, host->max_settings);
    ok = false;
  } else if (host->max_settings > host->setting_count) {
    out.printf("SL_VALIDATE INFO [depth %u] '%s': only %u/%u settings registered - potentially %u unused slots wasting memory\n",
               depth, seg, host->setting_count, host->max_settings, host->max_settings - host->setting_count);
  }
  if (host->max_children > 0 && host->child_count >= host->max_children) {
    out.printf("SL_VALIDATE WARNING [depth %u] '%s': children at capacity (%u/%u)"
               " - any excess register_child() calls were silently dropped\n",
               depth, seg, host->child_count, host->max_children);
    ok = false;
  } else if (host->max_children > host->child_count) {
    out.printf("SL_VALIDATE INFO [depth %u] '%s': only %u/%u children registered - potentially %u unused slots wasting memory\n",
               depth, seg, host->child_count, host->max_children, host->max_children - host->child_count);
  }
  for (uint8_t i = 0; i < host->child_count; ++i)
    ok &= sl_validate_tree_recursive(host->children[i].host, out, depth + 1);

  //out.printf("SL_VALIDATE INFO [depth %u] '%s': %u settings, %u children using %u RAM\n", depth, seg, host->setting_count, host->child_count, (uint32_t)sizeof(ISaveableSettingHost) + (uint32_t)host->max_settings * sizeof(ISaveableSettingHost::SettingEntry) + (uint32_t)host->max_children * sizeof(ISaveableSettingHost::ChildEntry));
  return ok;
}

bool sl_validate_tree(ISaveableSettingHost* root, Print& out) {
  if (!root) { out.println(F("SL_VALIDATE: root is null")); return false; }
  if (sl_setting_arena) {
    size_t used = sl_setting_arena->bytes_used();
    size_t cap  = sl_setting_arena->capacity;
    out.printf("SL_VALIDATE: Arena usage: %u / %u bytes (%.1f%%)\n",
               (unsigned)used, (unsigned)cap, cap ? 100.0f * used / cap : 0.0f);
    if (used >= cap)
      out.printf("SL_VALIDATE WARNING: Arena EXHAUSTED (%u/%u) - settings may have fallen back to heap or borrowed pointers!\n",
                 (unsigned)used, (unsigned)cap);
    else if (used * 10 >= cap * 9)
      out.printf("SL_VALIDATE WARNING: Arena >90%% full (%u/%u) - consider increasing arena size\n",
                 (unsigned)used, (unsigned)cap);
  }
  bool ok = sl_validate_tree_recursive(root, out, 0);
  if (ok) out.println(F("SL_VALIDATE: tree OK - no nodes at capacity or missing path segments!"));
  return ok;
}

void debug_print_file(const char *filename) {
    if (!FOUNDLING_SERIAL_CONNECTED) return;
  // for some reason we still get that fucking problem where the system freezes when we try to 
  // output lots of serial :/ especially when the app is running, rather than during setup()..
  // tried atomic, yielding, waiting for avail, delays, flushing... nothing seems to fix it
  // dont know what else to try!
  // ATOMIC() {
    Serial_printf("debug_print_file: Attempting to open file '%s' for reading...\n", filename);
    // //Serial.flush();
    #ifdef ENABLE_SD
      File f = SD.open(filename, FILE_READ);
    #elif defined(ENABLE_LITTLEFS)
      File f = LittleFS.open(filename, "r");
    #else
      Serial_println("No filesystem enabled for debug_print_file");
      return;
    #endif

    if (f) {
      foundling::SerialPacket packet;
      if (packet) {
        packet.print("###\ndebug_print_file showing contents of ");
        packet.println(filename);
        uint8_t buffer[128];
        while (packet && f.available()) {
          const int count = f.read(buffer, sizeof(buffer));
          if (count <= 0) break;
          packet.write(buffer, (size_t)count);
        }
        packet.printf("debug_print_file: Finished showing contents of %s\n", filename);
        packet.finish();
      }
      f.close();
      //Serial.flush();
    } else {
      Serial_printf("debug_print_file: File '%s' does not exist\n", filename);
      //Serial.flush();
    }
  // }
}

#endif