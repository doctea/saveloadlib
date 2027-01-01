const fs = require('fs');
const os = require('os');
const path = require('path');
const { spawnSync } = require('child_process');

const implementation = fs.readFileSync(path.join(__dirname, '../../src/sl_file_io.cpp'), 'utf8');
const header = fs.readFileSync(path.join(__dirname, '../../include/saveloadlib.h'), 'utf8');
const extract = (expression, text = implementation) => {
    const match = text.match(expression);
    if (!match) throw new Error(`Could not find ${expression}`);
    return match[0];
};
const lineRenamer = extract(/using SL_LineRenamer = [\s\S]*?\n\}/, header);
const parser = extract(/int sl_tokenise_inplace\([\s\S]*?(?=bool sl_parse_line_buffer_into)/);
const parseLine = extract(/bool sl_parse_line_buffer_into\([\s\S]*?(?=SL_FileReadReport sl_read_file_lines)/);
const fileReader = extract(/SL_FileReadReport sl_read_file_lines\([\s\S]*?(?=static bool sl_load_legacy_line)/);
const legacyLoaders = extract(/static bool sl_load_legacy_line\([\s\S]*?(?=bool sl_load_from_linkedlist_into)/);
const linkedLoaders = extract(/bool sl_load_from_linkedlist_into\([\s\S]*?(?=static void sl_apply_best_effort_line)/);
const directLoader = extract(/static void sl_apply_best_effort_line\([\s\S]*?(?=static bool sl_stage_change_line)/);
const changesetFileLoader = extract(/static bool sl_stage_change_line\([\s\S]*$/).replace(/\n#endif\s*$/, '');
const source = `
#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include "GenericList.h"
#define ENABLE_SD
#define FILE_READ 0
#define FILE_WRITE 1
#define SL_MAX_LINE 512
#define SL_MAX_PATH_FOR_TEMP 128
#define SL_SAVE_END_MARKER "#saveloadlib_end"
#define Serial_printf(...) ((void)0)
#define Warn_printf(...) ((void)0)
${lineRenamer}
using sl_scope_t = uint8_t;
struct ISaveableSettingHost;
struct SL_FileReadReport {
    bool opened;
    bool read_ok;
    bool bulk_read;
    bool callback_failed;
    size_t lines_read;
    size_t oversized_lines;
};
using SL_FileLineCallback = bool (*)(char*, void*);
struct SL_LegacyLoadContext {
    ISaveableSettingHost* root;
    sl_scope_t scope;
};
struct String {
    std::string text;
    String() = default;
    String(const char *value) : text(value) {}
    void toCharArray(char *output, size_t size) const { std::strncpy(output, text.c_str(), size - 1); output[size - 1] = 0; }
};
struct ISaveableSettingHost {
    const char *path_segment;
    std::map<std::string, std::string> loaded;
    int notifications = 0;
    bool load_line(char **segments, int count, const char *value, sl_scope_t scope) {
        if (scope != 4 || count == 0) return false;
        std::string key = segments[0];
        for (int index = 1; index < count; ++index) key += std::string("~") + segments[index];
        if (key == "missing" || std::strcmp(value, "reject") == 0) return false;
        loaded[key] = value;
        return true;
    }
};
ISaveableSettingHost *SL_ROOT = nullptr;
void sl_notify_after_load(ISaveableSettingHost *root) { ++root->notifications; }
struct File {
    const std::string *data = nullptr;
    size_t offset = 0;
    explicit operator bool() const { return data != nullptr; }
    size_t size() const { return data->size(); }
    size_t position() const { return offset; }
    void seek(size_t position) { offset = position; }
    size_t read(uint8_t *buffer, size_t length) { std::memcpy(buffer, data->data() + offset, length); offset += length; return length; }
    bool available() const { return offset < data->size(); }
    size_t readBytesUntil(char delimiter, char *buffer, size_t length) {
        size_t used = 0;
        while (available() && used < length) { char value = (*data)[offset++]; if (value == delimiter) break; buffer[used++] = value; }
        return used;
    }
    void close() {}
};
struct Storage {
    std::map<std::string, std::string> files;
    File open(const char *path, int) { auto found = files.find(path); return found == files.end() ? File{} : File{&found->second, 0}; }
    bool exists(const char *path) { return files.count(path) != 0; }
    bool remove(const char *path) { return files.erase(path) != 0; }
    bool rename(const char *from, const char *to) { files[to] = files[from]; return remove(from); }
} SD;
static char *sl_file_read_buf = nullptr;
static size_t sl_file_read_buf_size = 0;
${parser}
${parseLine}
${fileReader}
${legacyLoaders}
${linkedLoaders}
int main() {
    ISaveableSettingHost global{"root"}, target{"other"};
    SL_ROOT = &global;
    SD.files["preset"] = "#header\\nvalue=42\\nchild~amount=0.5\\n";
    assert(sl_load_from_file_into(&target, "preset", 4));
    assert(target.loaded["value"] == "42" && target.loaded["child~amount"] == "0.5");
    assert(target.notifications == 1 && global.loaded.empty() && SL_ROOT == &global);
    char bulk[512]; sl_file_read_buf = bulk; sl_file_read_buf_size = sizeof(bulk);
    target.loaded.clear();
    assert(sl_load_from_file_into(&target, "preset", 4));
    assert(target.loaded["value"] == "42" && target.loaded["child~amount"] == "0.5");
    assert(target.notifications == 2);
    assert(!sl_load_from_file_into(&target, "missing", 4) && target.notifications == 2);
    GenericList<String> lines; lines.add(String("value=17")); lines.add(String("child~amount=1")); lines.add(String("other=5"));
    assert(sl_load_from_linkedlist_into(&target, lines, 4));
    assert(target.loaded["value"] == "17" && target.loaded["child~amount"] == "1" && target.loaded["other"] == "5" && target.notifications == 3);
    assert(sl_load_from_linkedlist("ignored", lines, 4));
    assert(global.loaded["value"] == "17" && global.notifications == 1);
    target.loaded.clear();
    char held[64]; size_t held_length = 0;
    assert(sl_read_file_into_buffer("preset", held, sizeof(held), held_length) && held_length == SD.files["preset"].size());
    assert(target.loaded.empty());
    const int notified_before = target.notifications;
    assert(sl_load_from_buffer_into(&target, held, held_length, 4));
    assert(target.loaded["value"] == "42" && target.loaded["child~amount"] == "0.5" && target.notifications == notified_before + 1);
    target.loaded.clear();
    assert(sl_load_from_buffer_into(&target, held, held_length, 4) && target.loaded["value"] == "42");
    assert(!sl_read_file_into_buffer("preset", held, 4, held_length) && held_length == 0);
    assert(!sl_read_file_into_buffer("missing", held, sizeof(held), held_length));
    target.loaded.clear();
    assert(sl_load_from_file_into(&target, "preset", 2));
    assert(target.loaded.empty());
}
`;
const integrationSource = `
#include <cassert>
#include <map>
#include <string>
#include "saveloadlib.h"
#define ENABLE_SD
#define FILE_READ 0
#define FILE_WRITE 1
SerialStub Serial;
const char *warning_label = "";
char linebuf[SL_MAX_LINE];
ISaveableSettingHost *SL_ROOT = nullptr;
SL_ArenaBase *sl_setting_arena = nullptr;
char sl_seg_pool[SL_SEG_POOL_SIZE], sl_label_pool[SL_LABEL_POOL_SIZE];
uint16_t sl_seg_pool_used = 0, sl_label_pool_used = 0;
static char *sl_file_read_buf = nullptr;
static size_t sl_file_read_buf_size = 0;
static size_t read_limit = static_cast<size_t>(-1);
static size_t stream_limit = static_cast<size_t>(-1);
void sl_notify_after_load(ISaveableSettingHost *root) {
    root->on_after_load();
    for (int index = 0; index < root->child_count; ++index) sl_notify_after_load(root->children[index].host);
}
struct File {
    const std::string *data = nullptr; std::string *output = nullptr; size_t offset = 0;
    File() = default;
    File(const std::string *input, size_t position = 0, std::string *target = nullptr)
        : data(input), output(target), offset(position) {}
    explicit operator bool() const { return data != nullptr || output != nullptr; }
    size_t size() const { return data ? data->size() : 0; }
    size_t read(uint8_t *buffer, size_t length) { if (length > read_limit) length = read_limit; std::memcpy(buffer, data->data() + offset, length); offset += length; return length; }
    size_t position() const { return offset; }
    void seek(size_t position) { offset = position; }
    bool available() const { return offset < data->size() && offset < stream_limit; }
    size_t readBytesUntil(char delimiter, char *buffer, size_t length) {
        size_t used = 0; while (available() && used < length) { char value = (*data)[offset++]; if (value == delimiter) break; buffer[used++] = value; } return used;
    }
    size_t println(const char *line) { if (!output) return 0; output->append(line); output->push_back('\\n'); return std::strlen(line) + 1; }
    void close() {}
};
struct Storage {
    std::map<std::string, std::string> files;
    File open(const char *path, int mode) {
        if (mode == FILE_WRITE) { std::string &text = files[path]; text.clear(); return File(&text, 0, &text); }
        auto found = files.find(path); return found == files.end() ? File{} : File(&found->second);
    }
    bool exists(const char *path) { return files.count(path) != 0; }
    bool remove(const char *path) { return files.erase(path) != 0; }
    bool rename(const char *from, const char *to) { files[to] = files[from]; return remove(from); }
} SD;
${parser}
${parseLine}
${fileReader}
${legacyLoaders}
${linkedLoaders}
${directLoader}
${changesetFileLoader}
struct IntSetting : SaveableSettingBase {
    int *value;
    IntSetting(const char *name, int *target) : value(target) { set_label_static(name); }
    const char *get_line() override { static char output[32]; std::snprintf(output, sizeof(output), "%s=%d", label, *value); return output; }
    bool parse_key_value(const char *, const char *text) override {
        if (std::strcmp(text, "reject") == 0) return false;
        *value = std::atoi(text);
        return true;
    }
};
struct Leaf : SHStorage<0, 1> {
    int value = 0, notified = 0; IntSetting setting{"modslots", &value};
    Leaf() { set_path_segment("Parameter"); register_setting(&setting, SL_SCOPE_SCENE); }
    void on_after_load() override { ++notified; }
};
struct Mixer : SHStorage<1, 1> {
    int value = 0, notified = 0; IntSetting setting{"Input Type", &value}; Leaf leaf;
    Mixer(const char *name) { set_path_segment(name); register_setting(&setting, SL_SCOPE_SCENE); register_child(&leaf); }
    void on_after_load() override { ++notified; }
};
struct ChangeHost : SHStorage<0, 1> {
    int value = 3, notifications = 0;
    IntSetting setting{"value", &value};
    ChangeHost() { set_path_segment("single"); register_setting(&setting, SL_SCOPE_ALL); }
    void on_after_load() override { ++notifications; }
};
struct DynamicHost : SHStorage<0, 0> {
    int value = 0, notifications = 0;
    DynamicHost() { set_path_segment("dynamic"); }
    bool resolve_dynamic_change_binding(char** segments, int count, sl_scope_t scope, SL_ChangeBinding& binding) override {
        if (count != 1 || std::strcmp(segments[0], "route") != 0 || !(scope & SL_SCOPE_SCENE)) return false;
        binding.owner = this;
        binding.context = this;
        binding.read_value = [](void* context, uintptr_t, char* output, size_t capacity) {
            std::snprintf(output, capacity, "%d", static_cast<DynamicHost*>(context)->value);
            return true;
        };
        binding.write_value = [](void* context, uintptr_t, const char* text) {
            static_cast<DynamicHost*>(context)->value = std::atoi(text);
            return true;
        };
        return true;
    }
    void on_after_load() override { ++notifications; }
};
static int allocations_left = -1;
static void* limited_alloc(size_t size) {
    if (allocations_left == 0) return nullptr;
    if (allocations_left > 0) --allocations_left;
    return std::malloc(size);
}
static bool exclude_locked(const char* line, void*) {
    return std::strncmp(line, "locked=", 7) != 0;
}
static void before_load(void *context) { ++*static_cast<int *>(context); }
struct FailureLog {
    std::string lines[4];
    SL_LoadFailure reasons[4];
    int count = 0;
};
static void record_failure(const char* line, SL_LoadFailure reason, void* context) {
    FailureLog* log = static_cast<FailureLog*>(context);
    if (log->count < 4) { log->lines[log->count] = line; log->reasons[log->count] = reason; }
    ++log->count;
}
int main() {
    ChangeHost direct;
    SL_LoadOwnerSlot owners[8];
    char direct_buffer[2048];
    SD.files["partial"] = "#header\\r\\n\\r\\nvalue=8\\nmissing=1\\nvalue=reject\\nvalue=12\\nvalue=12\\ninvalid\\n";
    int before_count = 0;
    sl_file_read_buf = direct_buffer; sl_file_read_buf_size = sizeof(direct_buffer);
    SL_LoadReport report = sl_load_best_effort_from_file_into(&direct, "partial", SL_SCOPE_SCENE, owners, 8, before_load, &before_count);
    assert(report.opened && report.read_ok && report.bulk_read && report.applied == 2 && report.unchanged == 1 && report.failed == 3 && report.unresolved == 1);
    assert(direct.value == 12 && direct.notifications == 1 && before_count == 1);
    sl_file_read_buf = nullptr; sl_file_read_buf_size = 0; direct.value = 3;
    report = sl_load_best_effort_from_file_into(&direct, "partial", SL_SCOPE_SCENE, owners, 8, before_load, &before_count);
    assert(report.read_ok && !report.bulk_read && report.applied == 2 && report.unchanged == 1 && report.failed == 3 && report.unresolved == 1);
    assert(direct.value == 12 && direct.notifications == 2 && before_count == 2);
    report = sl_load_best_effort_from_file_into(&direct, "missing", SL_SCOPE_SCENE, owners, 8, before_load, &before_count);
    assert(!report.opened && !report.read_ok && report.applied == 0 && before_count == 2);
    SD.files["empty"] = "#header\\n\\nvalue=12\\nmissing=1\\n";
    report = sl_load_best_effort_from_file_into(&direct, "empty", SL_SCOPE_SCENE, owners, 8, before_load, &before_count);
    assert(report.read_ok && report.unchanged == 1 && report.failed == 1 && before_count == 2 && direct.notifications == 2);
    SD.files["long"] = std::string(SL_MAX_LINE + 5, 'x') + "\\nvalue=13\\n";
    report = sl_load_best_effort_from_file_into(&direct, "long", SL_SCOPE_SCENE, owners, 8, before_load, &before_count);
    assert(report.read_ok && report.failed == 1 && report.applied == 1 && direct.value == 13);
    sl_file_read_buf = direct_buffer; sl_file_read_buf_size = sizeof(direct_buffer);
    SD.files["short"] = "value=14\\nvalue=999\\n"; read_limit = strlen("value=14\\nvalue=9");
    report = sl_load_best_effort_from_file_into(&direct, "short", SL_SCOPE_SCENE, owners, 8, before_load, &before_count);
    assert(report.opened && !report.read_ok && report.applied == 1 && direct.value == 14);
    read_limit = static_cast<size_t>(-1);
    sl_file_read_buf = nullptr; sl_file_read_buf_size = 0;
    SD.files["stream_short"] = "value=16\\nvalue=999\\n";
    stream_limit = strlen("value=16\\nvalue=9");
    report = sl_load_best_effort_from_file_into(&direct, "stream_short", SL_SCOPE_SCENE, owners, 8, before_load, &before_count);
    assert(!report.read_ok && report.applied == 1 && direct.value == 16);
    stream_limit = static_cast<size_t>(-1);
    SD.files["no_newline"] = "value=19";
    for (bool bulk : {false, true}) {
        direct.value = 3;
        sl_file_read_buf = bulk ? direct_buffer : nullptr;
        sl_file_read_buf_size = bulk ? sizeof(direct_buffer) : 0;
        report = sl_load_best_effort_from_file_into(&direct, "no_newline", SL_SCOPE_SCENE, owners, 8);
        assert(report.opened && report.read_ok && report.bulk_read == bulk);
        assert(report.applied == 1 && direct.value == 19);
    }
    DynamicHost dynamic;
    SD.files["dynamic"] = "dynamic~route=7\\ndynamic~route=7\\n";
    report = sl_load_best_effort_from_file_into(&dynamic, "dynamic", SL_SCOPE_SCENE, owners, 8, before_load, &before_count);
    assert(report.read_ok && report.applied == 1 && report.unchanged == 1 && dynamic.value == 7 && dynamic.notifications == 1);
    Mixer workspace_host("mix");
    SD.files["owners"] = "Input Type=3\\nParameter~modslots=4\\n";
    report = sl_load_best_effort_from_file_into(&workspace_host, "owners", SL_SCOPE_SCENE, owners, 1, nullptr, nullptr);
    assert(report.read_ok && report.applied == 1 && report.failed == 1 && report.owner_capacity_exceeded);
    assert(workspace_host.value == 3 && workspace_host.leaf.value == 0);
    assert(workspace_host.notified == 1 && workspace_host.leaf.notified == 0);

    // the optional failure callback gets each line that wasn't applied, as it was, and why
    ChangeHost reported;
    FailureLog log;
    report = sl_load_best_effort_from_file_into(&reported, "partial", SL_SCOPE_SCENE, owners, 8, nullptr, nullptr, record_failure, &log);
    assert(report.failed == 3 && report.applied == 2 && log.count == 3 && reported.value == 12);
    assert(log.lines[0] == "missing=1" && log.reasons[0] == SL_LoadFailure::UNRESOLVED);
    assert(log.lines[1] == "value=reject" && log.reasons[1] == SL_LoadFailure::REJECTED);
    assert(log.lines[2] == "invalid" && log.reasons[2] == SL_LoadFailure::MALFORMED);
    Mixer reported_workspace("mix");
    FailureLog workspace_log;
    report = sl_load_best_effort_from_file_into(&reported_workspace, "owners", SL_SCOPE_SCENE, owners, 1, nullptr, nullptr, record_failure, &workspace_log);
    assert(workspace_log.count == 1 && workspace_log.lines[0] == "Parameter~modslots=4");
    assert(workspace_log.reasons[0] == SL_LoadFailure::WORKSPACE_FULL);
    assert(std::strcmp(sl_load_failure_name(SL_LoadFailure::UNRESOLVED), "unknown setting") == 0);

    Mixer source("Mixer One"), destination("Mixer Two"), unrelated("root");
    SL_ROOT = &unrelated; source.value = 2; source.leaf.value = 77;
    GenericList<String> lines; sl_save_to_linkedlist(&source, lines, SL_SCOPE_SCENE);
    assert(sl_load_from_linkedlist_into(&destination, lines, SL_SCOPE_SCENE));
    assert(destination.value == 2 && destination.leaf.value == 77);
    assert(destination.notified == 1 && destination.leaf.notified == 1 && unrelated.notified == 0);
    assert(SL_ROOT == &unrelated);

    ChangeHost changes_host;
    SL_ChangeSet preview_set;
    assert(preview_set.stage_line("single~value=42"));
    assert(preview_set.stage_line("value=3"));
    assert(preview_set.stage_line("missing=1"));
    SL_ChangePreview preview = preview_set.preview(&changes_host);
    assert(preview.changed == 1 && preview.unchanged == 1 && preview.unresolved == 1);
    assert(changes_host.value == 3);

    SL_ChangeSet changes, undo, redo;
    assert(changes.stage_buffer("#snapshot\\nsingle~value=42\\n"));
    assert(changes.apply(&changes_host, undo));
    assert(changes_host.value == 42 && changes_host.notifications == 1);
    assert(undo.apply(&changes_host, redo));
    assert(changes_host.value == 3 && changes_host.notifications == 2);
    assert(redo.apply(&changes_host, undo));
    assert(changes_host.value == 42);
    ChangeHost partial_host;
    SL_ChangeSet partial, partial_undo(SL_SCOPE_ALL, limited_alloc, std::free);
    assert(partial.stage_buffer("missing=1\\nsingle~value=45\\nsingle~value=reject\\nsingle~value=55\\n"));
    bool partial_undo_complete = false;
    assert(!partial.apply_best_effort(&partial_host, partial_undo, partial_undo_complete));
    assert(partial_host.value == 55 && partial_host.notifications == 1);
    assert(partial_undo_complete && partial_undo.size() == 2);
    allocations_left = 0;
    assert(partial_undo.apply_without_undo(&partial_host));
    assert(partial_host.value == 3 && partial_host.notifications == 2);
    assert(allocations_left == 0);
    allocations_left = -1;
    ChangeHost exhausted_host;
    SL_ChangeSet exhausted_changes, exhausted_undo(SL_SCOPE_ALL, limited_alloc, std::free);
    assert(exhausted_changes.stage_line("value=66"));
    bool undo_complete = true;
    allocations_left = 0;
    assert(exhausted_changes.apply_best_effort(&exhausted_host, exhausted_undo, undo_complete));
    assert(exhausted_host.value == 66 && exhausted_host.notifications == 1);
    assert(!undo_complete && exhausted_undo.size() == 0);
    allocations_left = -1;
    SL_ChangeSet saved;
    assert(saved.stage_tree(&changes_host));
    SL_ChangePreview saved_preview = saved.preview(&changes_host);
    assert(saved_preview.changed == 0 && saved_preview.unchanged == 1);

    SL_ChangeSet baseline, live, diff;
    assert(baseline.stage_tree(&changes_host));
    changes_host.value = 17;
    assert(live.stage_tree(&changes_host));
    assert(diff.replace_with_diff(baseline, live));
    assert(diff.size() == 1 && changes_host.value == 17);
    assert(std::strcmp(diff.line_at(0), "value=17") == 0);
    assert(diff.line_at(1) == nullptr);
    assert(live.stage_line("value=42"));
    assert(diff.replace_with_diff(baseline, live) && diff.size() == 0);
    assert(live.stage_line("value=18"));
    assert(diff.replace_with_diff(baseline, live) && diff.size() == 1);
    assert(std::strcmp(diff.line_at(0), "value=18") == 0);
    assert(baseline.stage_line("locked=0") && live.stage_line("locked=1"));
    assert(diff.replace_with_diff(baseline, live, exclude_locked) && diff.size() == 1);
    assert(live.stage_line("unknown=3"));
    assert(!diff.replace_with_diff(baseline, live) && diff.size() == 1);
    SL_ChangeSet malformed;
    assert(malformed.stage_line("single~~value=4"));
    assert(!diff.replace_with_diff(baseline, malformed) && diff.size() == 1);
    for (int budget = 0; budget < 2; ++budget) {
        allocations_left = -1;
        SL_ChangeSet limited(SL_SCOPE_ALL, limited_alloc, std::free);
        assert(limited.stage_line("retained=9"));
        SL_ChangeSet new_live;
        assert(new_live.stage_line("value=19"));
        allocations_left = budget;
        assert(!limited.replace_with_diff(baseline, new_live));
        assert(limited.size() == 1 && std::strcmp(limited.line_at(0), "retained=9") == 0);
    }
    allocations_left = -1;
    saved.invalidate_resolution();
    changes_host.value = 42;
    assert(saved.preview(&changes_host).unchanged == 1);

    SD.files["changeset"] = "#header\\nsingle~value=17\\n";
    char bulk_file_buffer[128];
    sl_file_read_buf = bulk_file_buffer;
    sl_file_read_buf_size = sizeof(bulk_file_buffer);
    SL_ChangeSet from_bulk_file;
    assert(from_bulk_file.stage_file("changeset"));
    SL_ChangePreview bulk_preview = from_bulk_file.preview(&changes_host);
    assert(bulk_preview.changed == 1 && changes_host.value == 42);
    ChangeHost preloaded_destination;
    assert(preloaded_destination.value == 3);
    assert(from_bulk_file.apply_without_undo(&preloaded_destination));
    assert(preloaded_destination.value == 17 && preloaded_destination.notifications == 1);
    sl_file_read_buf = nullptr;
    sl_file_read_buf_size = 0;
    SL_ChangeSet from_streamed_file;
    assert(from_streamed_file.stage_file("changeset"));
    SL_ChangePreview streamed_preview = from_streamed_file.preview(&changes_host);
    assert(streamed_preview.changed == 1 && changes_host.value == 42);
    assert(saved.write_to_file("saved_changeset"));
    SL_ChangeSet saved_from_file;
    assert(saved_from_file.stage_file("saved_changeset"));
    SL_ChangePreview file_round_trip = saved_from_file.preview(&changes_host);
    assert(file_round_trip.changed == 0 && file_round_trip.unchanged == 1);

    // saves go through a .tmp file; a finished one is recovered if the real file is missing
    assert(!SD.exists("saved_changeset.tmp"));
    SD.rename("saved_changeset", "saved_changeset.tmp");
    SL_ChangeSet recovered;
    assert(recovered.stage_file("saved_changeset") && recovered.preview(&changes_host).unchanged == 1);
    assert(SD.exists("saved_changeset") && !SD.exists("saved_changeset.tmp"));
    SD.files["unfinished.tmp"] = "value=99\\n";
    assert(!recovered.stage_file("unfinished") && !SD.exists("unfinished"));

    for (int index = 0; index < lines.size(); ++index) SD.files["preset"] += std::string(lines.get(index).c_str()) + "\\n";
    destination.value = destination.leaf.value = 0;
    assert(sl_load_from_file_into(&destination, "preset", SL_SCOPE_SCENE));
    assert(destination.value == 2 && destination.leaf.value == 77);
}
`;
const temporary = fs.mkdtempSync(path.join(os.tmpdir(), 'saveload-subtree-'));
try {
    const cpp = path.join(temporary, 'test.cpp');
    const binary = path.join(temporary, process.platform === 'win32' ? 'test.exe' : 'test');
    fs.writeFileSync(cpp, source);
    const compile = spawnSync(process.env.CXX || 'g++', ['-std=c++14', '-fsanitize=undefined', '-I' + path.join(__dirname, '../../../foundling/include'), cpp, '-o', binary], { stdio: 'inherit' });
    if (compile.error || compile.status !== 0) throw compile.error || new Error('Compilation failed');
    const run = spawnSync(binary, [], { stdio: 'inherit' });
    if (run.error || run.status !== 0) throw run.error || new Error('Subtree load test failed');
    fs.writeFileSync(cpp, integrationSource);
    const includes = [path.join(__dirname, 'stubs'), path.join(__dirname, '../../include'), path.join(__dirname, '../../../foundling/include')];
    const integratedCompile = spawnSync(process.env.CXX || 'g++', ['-std=c++14', '-fsanitize=undefined', ...includes.map(dir => '-I' + dir), cpp, '-o', binary], { stdio: 'inherit' });
    if (integratedCompile.error || integratedCompile.status !== 0) throw integratedCompile.error || new Error('Tree integration compilation failed');
    const integratedRun = spawnSync(binary, [], { stdio: 'inherit' });
    if (integratedRun.error || integratedRun.status !== 0) throw integratedRun.error || new Error('Tree integration test failed');
    console.log('Subtree file, bulk, in-memory, and scope checks passed.');
} finally {
    fs.rmSync(temporary, { recursive: true, force: true });
}