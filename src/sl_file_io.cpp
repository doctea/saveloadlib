// saveloadlib file loading and staged loading helpers.

#if defined(ENABLE_SD) || defined(ENABLE_LITTLEFS)

#include <Arduino.h>
#include "shared_debug.h"
#include "saveloadlib.h"

static char*  sl_file_read_buf      = nullptr;
static size_t sl_file_read_buf_size = 0;

void sl_set_file_read_buffer(char* buf, size_t size) {
  sl_file_read_buf = buf;
  sl_file_read_buf_size = size;
}

int sl_tokenise_inplace(char* left, char* segs[], int max_segs) {
  int count = 0;
  char* p = left;
  if (*p == '\0') return 0;
  segs[count++] = p;
  while (*p && count < max_segs) {
    if (*p == '~') {
      *p = '\0';
      if (*(p + 1) != '\0') segs[count++] = p + 1;
    }
    ++p;
  }
  return count;
}

bool sl_parse_line_buffer_into(ISaveableSettingHost* root, char* linebuf, sl_scope_t scope) {
  if (!root) return false;

  size_t length = strlen(linebuf);
  while (length && (linebuf[length - 1] == '\n' || linebuf[length - 1] == '\r')) {
    linebuf[--length] = '\0';
  }
  if (length == 0 || linebuf[0] == '#') return false;

  char* equals = strchr(linebuf, '=');
  if (!equals) return false;

  *equals = '\0';
  char* segments[32];
  int segment_count = sl_tokenise_inplace(linebuf, segments, 32);
  if (segment_count <= 0) return false;

  if (segment_count > 1 && root->path_segment
      && strcmp(root->path_segment, segments[0]) == 0) {
    return root->load_line(segments + 1, segment_count - 1, equals + 1, scope);
  }
  return root->load_line(segments, segment_count, equals + 1, scope);
}

// Gives a line to callback, after the project's renamer (if any) has had a chance to change it.
static bool sl_deliver_line(char* line, SL_FileLineCallback callback, void* context) {
  if (!sl_line_renamer()) return callback(line, context);
  char renamed[SL_MAX_LINE + 1];
  if (sl_line_renamer()(line, renamed, SL_MAX_LINE)) return callback(renamed, context);
  return callback(line, context);
}

// Passes each line of text already in memory to callback. The text isn't changed.
// If the text was read short (report.read_ok false), a last line with no newline is dropped.
static void sl_read_lines_from_buffer(
  const char* buffer,
  size_t length,
  SL_FileLineCallback callback,
  void* context,
  SL_FileReadReport& report
) {
  char line[SL_MAX_LINE + 1];
  const char* cursor = buffer;
  const char* end = buffer + length;
  while (cursor < end) {
    const char* newline = (const char*)memchr(cursor, '\n', (size_t)(end - cursor));
    if (!newline && !report.read_ok) break;
    size_t line_length = newline
      ? (size_t)(newline - cursor)
      : (size_t)(end - cursor);

    if (line_length >= SL_MAX_LINE) {
      Serial_printf(F("Oversized line of length %d: %.*s\n"), (int)line_length, (int)line_length, cursor);
      ++report.oversized_lines;
    } else {
      memcpy(line, cursor, line_length);
      line[line_length] = '\0';
      ++report.lines_read;
      if (!sl_deliver_line(line, callback, context)) {
        Serial_printf(F("Callback failed for line: %s\n"), line);
        report.callback_failed = true;
      }
    }
    cursor = newline ? newline + 1 : end;
  }
}

// ── Safe saves ───────────────────────────────────────────────────────────────
// A save is written to "<path>.tmp" first. Only when that file is complete and closed does it
// replace <path>, so a power cut or a failed write mid-save leaves the previous file intact.
// If the power goes in the moment between removing <path> and renaming the temp file over it,
// the next load finds <path> missing and the .tmp beside it, and promotes it, but only if the
// .tmp ends with the end marker that is written last, so a half-written file is never used.

bool sl_temp_path_for(const char* path, char* out, size_t capacity) {
  if (!path || !out || capacity == 0) return false;
  const int written = snprintf(out, capacity, "%s.tmp", path);
  return written > 0 && (size_t)written < capacity;
}

static bool sl_fs_exists(const char* path) {
#if defined(ENABLE_SD)
  return SD.exists(path);
#else
  return LittleFS.exists(path);
#endif
}

static bool sl_fs_remove(const char* path) {
#if defined(ENABLE_SD)
  return SD.remove(path);
#else
  return LittleFS.remove(path);
#endif
}

static bool sl_fs_rename(const char* from, const char* to) {
#if defined(ENABLE_SD)
  return SD.rename(from, to);
#else
  return LittleFS.rename(from, to);
#endif
}

// Opens a fresh, empty file for writing. (SD's FILE_WRITE appends to an existing file, so any
// leftover file is removed first.)
File sl_open_new_file_for_write(const char* path) {
  if (sl_fs_exists(path)) sl_fs_remove(path);
#if defined(ENABLE_SD)
  return SD.open(path, FILE_WRITE);
#else
  return LittleFS.open(path, "w");
#endif
}

// Replace path with the finished temp file.
bool sl_replace_with_temp(const char* temp_path, const char* path) {
  if (sl_fs_exists(path) && !sl_fs_remove(path)) return false;
  return sl_fs_rename(temp_path, path);
}

// Throw away an unfinished temp file after a failed save.
void sl_discard_temp(const char* temp_path) {
  if (sl_fs_exists(temp_path)) sl_fs_remove(temp_path);
}

// True if the file's last line is SL_SAVE_END_MARKER, i.e. the save that wrote it finished.
static bool sl_file_has_end_marker(const char* path) {
#if defined(ENABLE_SD)
  File file = SD.open(path, FILE_READ);
#else
  File file = LittleFS.open(path, "r");
#endif
  if (!file) return false;
  char tail[40] = {0};
  const size_t size = (size_t)file.size();
  const size_t want = size < sizeof(tail) - 1 ? size : sizeof(tail) - 1;
  file.seek(size - want);
  const size_t got = file.read((uint8_t*)tail, want);
  file.close();
  tail[got] = '\0';
  return strstr(tail, SL_SAVE_END_MARKER) != nullptr;
}

bool sl_recover_interrupted_save(const char* path) {
  char temp_path[SL_MAX_PATH_FOR_TEMP];
  if (!sl_temp_path_for(path, temp_path, sizeof(temp_path))) return false;
  if (sl_fs_exists(path) || !sl_fs_exists(temp_path)) return false;
  if (!sl_file_has_end_marker(temp_path)) return false;    // the save never finished
  Warn_printf("saveloadlib: %s was missing; restoring it from %s\n", path, temp_path);
  return sl_fs_rename(temp_path, path);
}

SL_FileReadReport sl_read_file_lines(
  const char* path,
  SL_FileLineCallback callback,
  void* context
) {
  SL_FileReadReport report = {false, false, false, false, 0, 0};
  if (!path || !callback) return report;
  sl_recover_interrupted_save(path);

#if defined(ENABLE_SD)
  File file = SD.open(path, FILE_READ);
#elif defined(ENABLE_LITTLEFS)
  File file = LittleFS.open(path, "r");
#endif
  if (!file) return report;

  report.opened = true;
  report.read_ok = true;
  char line[SL_MAX_LINE + 1];

  size_t file_size = (size_t)file.size();
  if (sl_file_read_buf && sl_file_read_buf_size > 0
      && file_size > 0 && file_size < sl_file_read_buf_size) {
    size_t got = file.read((uint8_t*)sl_file_read_buf, file_size);
    file.close();
    report.bulk_read = true;
    report.read_ok = got == file_size;
    sl_read_lines_from_buffer(sl_file_read_buf, got, callback, context, report);
    return report;
  }

  while (file.available()) {
    size_t line_start = (size_t)file.position();
    size_t length = file.readBytesUntil('\n', line, SL_MAX_LINE);
    size_t line_end = (size_t)file.position();
    if (
      line_end == line_start
      || (length < SL_MAX_LINE
        && line_end - line_start == length
        && line_end != file_size)
    ) {
      report.read_ok = false;
      break;
    }
    if (length >= SL_MAX_LINE) {
      ++report.oversized_lines;
      while (file.available()) {
        size_t remaining = file.readBytesUntil('\n', line, SL_MAX_LINE);
        if (remaining < SL_MAX_LINE) break;
      }
      continue;
    }

    line[length] = '\0';
    ++report.lines_read;
    if (!sl_deliver_line(line, callback, context)) report.callback_failed = true;
  }

  if ((size_t)file.position() != file_size) report.read_ok = false;
  file.close();
  return report;
}

bool sl_parse_line_buffer(char* linebuf, sl_scope_t scope) {
  return sl_parse_line_buffer_into(SL_ROOT, linebuf, scope);
}

static bool sl_load_legacy_line(char* line, void* context) {
  SL_LegacyLoadContext* load = static_cast<SL_LegacyLoadContext*>(context);
  sl_parse_line_buffer_into(load->root, line, load->scope);
  return true;
}

bool sl_load_from_file_into(ISaveableSettingHost* root, const char* path, sl_scope_t scope) {
  if (!root || !path) return false;
  SL_LegacyLoadContext load = {root, scope};
  SL_FileReadReport report = sl_read_file_lines(path, sl_load_legacy_line, &load);
  if (!report.opened) return false;
  sl_notify_after_load(root);
  return report.read_ok;
}

bool sl_load_from_file(const char* path, sl_scope_t scope) {
  return sl_load_from_file_into(SL_ROOT, path, scope);
}

bool sl_read_file_into_buffer(const char* path, char* buffer, size_t capacity, size_t& length) {
  length = 0;
  if (!path || !buffer || capacity == 0) return false;
  sl_recover_interrupted_save(path);

#if defined(ENABLE_SD) && defined(SD_FAT_TEENSY_MODIFIED) && defined(__arm__)
  // Teensy's SD library: its SdFat file can live on the stack, where SD.open() would
  // allocate a File object. This is meant to be called after setup(), so it shouldn't allocate.
  FsFile file = SD.sdfs.open(path, O_RDONLY);    // (SD.h #undefs SDFAT_FILE, which is FsFile here)
  if (!file) return false;
  size_t file_size = (size_t)file.fileSize();
#else
  #if defined(ENABLE_SD)
    File file = SD.open(path, FILE_READ);
  #elif defined(ENABLE_LITTLEFS)
    File file = LittleFS.open(path, "r");
  #endif
  if (!file) return false;
  size_t file_size = (size_t)file.size();
#endif
  if (file_size > capacity) {
    file.close();
    return false;
  }
  size_t got = 0;
  if (file_size > 0) got = file.read((uint8_t*)buffer, file_size);
  file.close();
  if (got != file_size) return false;
  length = got;
  return true;
}

bool sl_load_from_buffer_into(
  ISaveableSettingHost* root,
  const char* buffer,
  size_t length,
  sl_scope_t scope
) {
  if (!root || (!buffer && length > 0)) return false;
  SL_LegacyLoadContext load = {root, scope};
  SL_FileReadReport report = {false, true, true, false, 0, 0};
  if (length > 0) sl_read_lines_from_buffer(buffer, length, sl_load_legacy_line, &load, report);
  sl_notify_after_load(root);
  return true;
}

bool sl_load_from_linkedlist_into(
  ISaveableSettingHost* root,
  const LinkedList<String>& lines,
  sl_scope_t scope
) {
  if (!root) return false;
  char linebuf[SL_MAX_LINE];
  for (size_t i = 0; i < lines.size(); ++i) {
    String line = lines.get(i);
    line.toCharArray(linebuf, sizeof(linebuf));
    sl_parse_line_buffer_into(root, linebuf, scope);
  }
  sl_notify_after_load(root);
  return true;
}

bool sl_load_from_linkedlist(const char* path, const LinkedList<String>& lines, sl_scope_t scope) {
  (void)path;
  return sl_load_from_linkedlist_into(SL_ROOT, lines, scope);
}

static void sl_apply_best_effort_line(
  ISaveableSettingHost* root,
  char* line,
  sl_scope_t scope,
  SL_LoadReport& report,
  SL_LoadOwnerSlot* owners,
  size_t owner_capacity,
  SL_LoadOwnerSlot*& first_owner,
  SL_LoadOwnerSlot*& last_owner,
  bool& started,
  void (*before_apply)(void*),
  void* context,
  SL_LoadFailureCallback on_failure,
  void* failure_context
) {
  while (*line == ' ' || *line == '\t') ++line;
  size_t length = strlen(line);
  while (length && line[length - 1] == '\r') line[--length] = '\0';
  if (!length || *line == '#') return;

  // the line is cut up in place below, so keep a copy for the failure callback
  char original[SL_MAX_LINE];
  original[0] = '\0';
  if (on_failure) {
    strncpy(original, line, sizeof(original) - 1);
    original[sizeof(original) - 1] = '\0';
  }
  // counts a line that wasn't applied, and tells the caller's callback if there is one
  auto fail = [&](SL_LoadFailure reason) {
    ++report.failed;
    if (reason == SL_LoadFailure::UNRESOLVED) ++report.unresolved;
    if (on_failure) on_failure(original, reason, failure_context);
  };

  char* equals = strchr(line, '=');
  if (!equals || equals == line || *line == '~' || equals[-1] == '~') {
    fail(SL_LoadFailure::MALFORMED);
    return;
  }

  *equals = '\0';
  char* segments[32];
  int count = 1;
  segments[0] = line;
  for (char* cursor = line; *cursor; ++cursor) {
    if (*cursor == '~') {
      if (cursor[1] == '~' || count == 32) {
        fail(SL_LoadFailure::MALFORMED);
        return;
      }
      *cursor = '\0';
      segments[count++] = cursor + 1;
    }
  }

  char** path = segments;
  if (count > 1 && root->get_path_segment()[0]
      && strcmp(root->get_path_segment(), segments[0]) == 0) {
    ++path;
    --count;
  }

  SL_ChangeBinding binding;
  if (!root->resolve_change_binding(path, count, scope, binding) || !binding.owner
      || (!binding.setting && (!binding.read_value || !binding.write_value))) {
    fail(SL_LoadFailure::UNRESOLVED);
    return;
  }

  char current[SL_MAX_LINE];
  if (binding.setting) {
    const char* existing = binding.setting->get_line();
    const char* existing_value = existing ? strchr(existing, '=') : nullptr;
    if (!existing_value || strlen(existing_value + 1) >= sizeof(current)) {
      fail(SL_LoadFailure::UNREADABLE);
      return;
    }
    strcpy(current, existing_value + 1);
  } else if (!binding.read_value(binding.context, binding.token, current, sizeof(current))) {
    fail(SL_LoadFailure::UNREADABLE);
    return;
  }

  const char* value = equals + 1;
  if (strcmp(current, value) == 0) {
    ++report.unchanged;
    return;
  }

  size_t slot_index = (reinterpret_cast<uintptr_t>(binding.owner) >> 3) % owner_capacity;
  size_t probes = 0;
  while (owners[slot_index].owner && owners[slot_index].owner != binding.owner
      && probes < owner_capacity) {
    slot_index = (slot_index + 1) % owner_capacity;
    ++probes;
  }
  if (probes == owner_capacity) {
    report.owner_capacity_exceeded = true;
    fail(SL_LoadFailure::WORKSPACE_FULL);
    return;
  }

  if (!started) {
    started = true;
    if (before_apply) before_apply(context);
  }

  bool applied = binding.setting
    ? binding.setting->parse_key_value(binding.setting->label, value)
    : binding.write_value(binding.context, binding.token, value);
  if (!applied) {
    fail(SL_LoadFailure::REJECTED);
    return;
  }

  SL_LoadOwnerSlot* slot = &owners[slot_index];
  if (!slot->owner) {
    slot->owner = binding.owner;
    if (last_owner) last_owner->next = slot;
    else first_owner = slot;
    last_owner = slot;
  }
  ++report.applied;
}

const char* sl_load_failure_name(SL_LoadFailure reason) {
  switch (reason) {
    case SL_LoadFailure::MALFORMED:       return "malformed";
    case SL_LoadFailure::UNRESOLVED:      return "unknown setting";
    case SL_LoadFailure::UNREADABLE:      return "can't read current value";
    case SL_LoadFailure::WORKSPACE_FULL:  return "workspace full";
    case SL_LoadFailure::REJECTED:        return "value rejected";
  }
  return "?";
}

struct SL_BestEffortLoadContext {
  ISaveableSettingHost* root;
  sl_scope_t scope;
  SL_LoadReport* report;
  SL_LoadOwnerSlot* owners;
  size_t owner_capacity;
  SL_LoadOwnerSlot* first_owner;
  SL_LoadOwnerSlot* last_owner;
  bool started;
  void (*before_apply)(void*);
  void* context;
  SL_LoadFailureCallback on_failure;
  void* failure_context;
};

static bool sl_apply_best_effort_line_callback(char* line, void* context) {
  SL_BestEffortLoadContext* load = static_cast<SL_BestEffortLoadContext*>(context);
  sl_apply_best_effort_line(load->root, line, load->scope, *load->report,
      load->owners, load->owner_capacity, load->first_owner, load->last_owner,
      load->started, load->before_apply, load->context, load->on_failure, load->failure_context);
  return true;
}

SL_LoadReport sl_load_best_effort_from_file_into(
  ISaveableSettingHost* root,
  const char* path,
  sl_scope_t scope,
  SL_LoadOwnerSlot* owners,
  size_t owner_capacity,
  void (*before_apply)(void*),
  void* context,
  SL_LoadFailureCallback on_failure,
  void* failure_context
) {
  SL_LoadReport report = {false, 0, 0, 0, 0, false, false, false};
  if (!root || !path || !owners || !owner_capacity) return report;

  memset(owners, 0, owner_capacity * sizeof(*owners));
  SL_BestEffortLoadContext load = {
    root, scope, &report, owners, owner_capacity,
    nullptr, nullptr, false, before_apply, context, on_failure, failure_context
  };
  SL_FileReadReport file_report = sl_read_file_lines(path, sl_apply_best_effort_line_callback, &load);
	report.opened = file_report.opened;
  report.read_ok = file_report.opened && file_report.read_ok;
  report.bulk_read = file_report.bulk_read;
  report.failed += file_report.oversized_lines;

  for (SL_LoadOwnerSlot* slot = load.first_owner; slot; slot = slot->next) {
    slot->owner->on_after_load();
  }
  return report;
}

static bool sl_stage_change_line(char* line, void* context) {
  return static_cast<SL_ChangeSet*>(context)->stage_line(line);
}

bool SL_ChangeSet::stage_file(const char* path) {
  if (!path) return false;
  clear();
  SL_FileReadReport report = sl_read_file_lines(path, sl_stage_change_line, this);
  return report.opened && report.read_ok && !report.callback_failed
    && report.oversized_lines == 0;
}

bool SL_ChangeSet::write_to_file(const char* path) const {
  if (!path) return false;
  char temp_path[SL_MAX_PATH_FOR_TEMP];
  if (!sl_temp_path_for(path, temp_path, sizeof(temp_path))) return false;
  File file = sl_open_new_file_for_write(temp_path);
  if (!file) return false;

  bool ok = true;
  char header[128];
  snprintf(header, sizeof(header), "#saveloadlib_version=" SL_LIB_VERSION);
  ok = ok && file.println(header) != 0;
  snprintf(header, sizeof(header), "#saveloadlib_format=" SL_FILE_FORMAT_VERSION_STR);
  ok = ok && file.println(header) != 0;
  snprintf(header, sizeof(header), "#saveloadlib_scope=0x%02X:%s",
      (unsigned)scope_, sl_scope_to_string(scope_));
  ok = ok && file.println(header) != 0;

  for (Entry* entry = head_; ok && entry; entry = entry->next) {
    ok = file.println(entry->line) != 0;
  }
  ok = ok && file.println(SL_SAVE_END_MARKER) != 0;
  file.close();

  if (!ok) {
    sl_discard_temp(temp_path);    // the previous file at path is untouched
    return false;
  }
  return sl_replace_with_temp(temp_path, path);
}

#endif
