#include <vector>
#include <string>

#include <unity.h>

#include "saveloadlib.h"
#include "saveload_settings.h"

class SingleIntHost : public SHStorage<0, 1> {
public:
    int value = 3;
    int notifications = 0;

    SingleIntHost() {
        set_path_segment("single");
    }

    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("value", "SingleIntHost", &value), SL_SCOPE_ALL);
    }

    void on_after_load() override { ++notifications; }
};

class ScopeHost : public SHStorage<0, 1> {
public:
    int value = 10;

    ScopeHost() {
        set_path_segment("scope");
    }

    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("project_only", "ScopeHost", &value), SL_SCOPE_PROJECT);
    }
};

class LeafHost : public SHStorage<0, 1> {
public:
    int note = 7;

    LeafHost() {
        set_path_segment("leaf");
    }

    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("note", "LeafHost", &note), SL_SCOPE_ALL);
    }
};

class MidHost : public SHStorage<1, 1> {
public:
    LeafHost* leaf = nullptr;
    bool enabled = true;

    MidHost(LeafHost* l) : leaf(l) {
        set_path_segment("mid");
    }

    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<bool>("enabled", "MidHost", &enabled), SL_SCOPE_ALL);
        if (leaf != nullptr) {
            leaf->setup_saveable_settings();
            register_child(leaf);
        }
    }
};

class RootHost : public SHStorage<1, 1> {
public:
    MidHost* mid = nullptr;
    int tempo = 120;

    RootHost(MidHost* m) : mid(m) {
        set_path_segment("root");
    }

    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("tempo", "RootHost", &tempo), SL_SCOPE_ALL);
        if (mid != nullptr) {
            mid->setup_saveable_settings();
            register_child(mid);
        }
    }
};

static void collect_line_cb(const char* line, void* ctx) {
    auto* out = static_cast<std::vector<std::string>*>(ctx);
    out->emplace_back(line ? line : "");
}

static bool load_path_line(ISaveableSettingHost* root, const char* line, sl_scope_t scope = SL_SCOPE_ALL) {
    if (root == nullptr || line == nullptr) return false;

    char buf[SL_MAX_LINE];
    std::strncpy(buf, line, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    char* eq = std::strchr(buf, '=');
    if (!eq) return false;
    *eq = '\0';

    char* value = eq + 1;
    char* segs[16] = {0};
    int seg_count = 0;

    char* token = std::strtok(buf, "~");
    while (token != nullptr && seg_count < 16) {
        segs[seg_count++] = token;
        token = std::strtok(nullptr, "~");
    }

    if (seg_count <= 0) return false;

    if (root->path_segment && std::strcmp(root->path_segment, segs[0]) == 0) {
        return root->load_line(segs + 1, seg_count - 1, value, scope);
    }
    return root->load_line(segs, seg_count, value, scope);
}

void test_lsaveable_round_trip() {
    SingleIntHost host;
    host.setup_saveable_settings();

    TEST_ASSERT_EQUAL_INT(1, host.setting_count);
    TEST_ASSERT_EQUAL_STRING("value=3", host.settings[0].setting->get_line());

    bool ok = load_path_line(&host, "value=42");
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_INT(42, host.value);
}

void test_scope_filtering_on_load() {
    ScopeHost host;
    host.setup_saveable_settings();

    bool scene_ok = load_path_line(&host, "project_only=99", SL_SCOPE_SCENE);
    TEST_ASSERT_FALSE(scene_ok);
    TEST_ASSERT_EQUAL_INT(10, host.value);

    bool project_ok = load_path_line(&host, "project_only=99", SL_SCOPE_PROJECT);
    TEST_ASSERT_TRUE(project_ok);
    TEST_ASSERT_EQUAL_INT(99, host.value);
}

void test_changeset_preview_apply_undo() {
    SingleIntHost host;
    host.setup_saveable_settings();

    SL_ChangeSet preview_set;
    TEST_ASSERT_TRUE(preview_set.stage_line("single~value=42"));
    TEST_ASSERT_TRUE(preview_set.stage_line("value=3"));
    TEST_ASSERT_TRUE(preview_set.stage_line("missing=1"));
    SL_ChangePreview preview = preview_set.preview(&host);
    TEST_ASSERT_EQUAL_INT(1, preview.changed);
    TEST_ASSERT_EQUAL_INT(1, preview.unchanged);
    TEST_ASSERT_EQUAL_INT(1, preview.unresolved);
    TEST_ASSERT_EQUAL_INT(3, host.value);

    SL_ChangeSet changes;
    SL_ChangeSet undo;
    SL_ChangeSet redo;
    TEST_ASSERT_TRUE(changes.stage_buffer("#snapshot\nsingle~value=42\n"));
    TEST_ASSERT_TRUE(changes.apply(&host, undo));
    TEST_ASSERT_EQUAL_INT(42, host.value);
    TEST_ASSERT_EQUAL_INT(1, host.notifications);
    TEST_ASSERT_EQUAL_INT(1, undo.size());

    TEST_ASSERT_TRUE(undo.apply(&host, redo));
    TEST_ASSERT_EQUAL_INT(3, host.value);
    TEST_ASSERT_EQUAL_INT(2, host.notifications);
    TEST_ASSERT_TRUE(redo.apply(&host, undo));
    TEST_ASSERT_EQUAL_INT(42, host.value);

    SL_ChangeSet saved;
    TEST_ASSERT_TRUE(saved.stage_tree(&host));
    SL_ChangePreview saved_preview = saved.preview(&host);
    TEST_ASSERT_EQUAL_INT(0, saved_preview.changed);
    TEST_ASSERT_EQUAL_INT(1, saved_preview.unchanged);
}

void test_three_level_nested_route_and_round_trip() {
    LeafHost leaf;
    MidHost mid(&leaf);
    RootHost root(&mid);
    root.setup_saveable_settings();

    std::vector<std::string> lines;
    char prefix[1] = {0};
    root.save_recursive(prefix, 0, collect_line_cb, &lines, SL_SCOPE_ALL);

    bool saw_nested_line = false;
    for (const auto& line : lines) {
        if (line == "mid~leaf~note=7") {
            saw_nested_line = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(saw_nested_line);

    bool ok = load_path_line(&root, "mid~leaf~note=31", SL_SCOPE_ALL);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_INT(31, leaf.note);
}

// Test pattern: Multiple settings per host (like Parameters, Conductor, etc.)
class MultiSettingHost : public SHStorage<0, 5> {
public:
    int tempo = 120;
    float bpm = 120.5f;
    int8_t midi_note = 60;
    bool enabled = true;
    uint8_t velocity = 100;

    MultiSettingHost() {
        set_path_segment("multi");
    }

    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("tempo", "MultiSettingHost", &tempo), SL_SCOPE_ALL);
        register_setting(new LSaveableSetting<float>("bpm", "MultiSettingHost", &bpm), SL_SCOPE_ALL);
        register_setting(new LSaveableSetting<int8_t>("midi_note", "MultiSettingHost", &midi_note), SL_SCOPE_ALL);
        register_setting(new LSaveableSetting<bool>("enabled", "MultiSettingHost", &enabled), SL_SCOPE_ALL);
        register_setting(new LSaveableSetting<uint8_t>("velocity", "MultiSettingHost", &velocity), SL_SCOPE_ALL);
    }
};

void test_multiple_settings_per_host() {
    MultiSettingHost host;
    host.setup_saveable_settings();

    TEST_ASSERT_EQUAL_INT(5, host.setting_count);

    // Test each setting round-trips correctly
    load_path_line(&host, "tempo=180");
    TEST_ASSERT_EQUAL_INT(180, host.tempo);

    load_path_line(&host, "bpm=125.5");
    TEST_ASSERT_EQUAL_FLOAT(125.5f, host.bpm);

    load_path_line(&host, "midi_note=72");
    TEST_ASSERT_EQUAL_INT(72, host.midi_note);

    load_path_line(&host, "enabled=0");
    TEST_ASSERT_FALSE(host.enabled);

    load_path_line(&host, "velocity=64");
    TEST_ASSERT_EQUAL_INT(64, host.velocity);
}

// Test pattern: Negative value handling (seen with MIDI note arrays, offsets)
class NegativeValueHost : public SHStorage<0, 3> {
public:
    int8_t offset = -5;
    int negative_int = -12345;
    float negative_float = -3.14f;

    NegativeValueHost() {
        set_path_segment("negval");
    }

    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int8_t>("offset", "NegativeValueHost", &offset), SL_SCOPE_ALL);
        register_setting(new LSaveableSetting<int>("neg_int", "NegativeValueHost", &negative_int), SL_SCOPE_ALL);
        register_setting(new LSaveableSetting<float>("neg_float", "NegativeValueHost", &negative_float), SL_SCOPE_ALL);
    }
};

void test_negative_value_round_trip() {
    NegativeValueHost host;
    host.setup_saveable_settings();

    // Test negative int8_t
    load_path_line(&host, "offset=-127");
    TEST_ASSERT_EQUAL_INT(-127, host.offset);

    // Test negative int32_t
    load_path_line(&host, "neg_int=-999999");
    TEST_ASSERT_EQUAL_INT(-999999, host.negative_int);

    // Test negative float
    load_path_line(&host, "neg_float=-99.99");
    TEST_ASSERT_EQUAL_FLOAT(-99.99f, host.negative_float);
}

// Test pattern: Multiple scope levels (SYSTEM calibration, PROJECT settings, SCENE performance)
class MultiScopeHost : public SHStorage<0, 3> {
public:
    int calibration = 100;   // SYSTEM scope
    int project_tempo = 120; // PROJECT scope
    int scene_volume = 64;   // SCENE scope

    MultiScopeHost() {
        set_path_segment("multiscope");
    }

    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("calibration", "MultiScopeHost", &calibration), SL_SCOPE_SYSTEM);
        register_setting(new LSaveableSetting<int>("tempo", "MultiScopeHost", &project_tempo), SL_SCOPE_PROJECT);
        register_setting(new LSaveableSetting<int>("volume", "MultiScopeHost", &scene_volume), SL_SCOPE_SCENE);
    }
};

void test_multiple_scope_filtering() {
    MultiScopeHost host;
    host.setup_saveable_settings();

    // SYSTEM scope should only accept SYSTEM settings
    bool system_ok = load_path_line(&host, "calibration=200", SL_SCOPE_SYSTEM);
    TEST_ASSERT_TRUE(system_ok);
    TEST_ASSERT_EQUAL_INT(200, host.calibration);

    bool project_from_system = load_path_line(&host, "tempo=140", SL_SCOPE_SYSTEM);
    TEST_ASSERT_FALSE(project_from_system);

    // PROJECT scope
    bool project_ok = load_path_line(&host, "tempo=140", SL_SCOPE_PROJECT);
    TEST_ASSERT_TRUE(project_ok);
    TEST_ASSERT_EQUAL_INT(140, host.project_tempo);

    // SCENE scope
    bool scene_ok = load_path_line(&host, "volume=80", SL_SCOPE_SCENE);
    TEST_ASSERT_TRUE(scene_ok);
    TEST_ASSERT_EQUAL_INT(80, host.scene_volume);
}

// Test pattern: Deep nesting with multiple scope levels (like SettingsRoot → Components → SubComponents)
class DeepLeafHost : public SHStorage<0, 2> {
public:
    int value_scene = 10;
    int value_project = 20;

    DeepLeafHost() {
        set_path_segment("deepleaf");
    }

    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("value_scene", "DeepLeafHost", &value_scene), SL_SCOPE_SCENE);
        register_setting(new LSaveableSetting<int>("value_project", "DeepLeafHost", &value_project), SL_SCOPE_PROJECT);
    }
};

class DeepMidHost : public SHStorage<1, 2> {
public:
    DeepLeafHost* leaf = nullptr;
    int mid_value = 50;

    DeepMidHost(DeepLeafHost* l) : leaf(l) {
        set_path_segment("deepmid");
    }

    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("mid_value", "DeepMidHost", &mid_value), SL_SCOPE_ALL);
        if (leaf != nullptr) {
            leaf->setup_saveable_settings();
            register_child(leaf);
        }
    }
};

class DeepRootHost : public SHStorage<1, 1> {
public:
    DeepMidHost* mid = nullptr;

    DeepRootHost(DeepMidHost* m) : mid(m) {
        set_path_segment("deeproot");
    }

    void setup_saveable_settings() override {
        if (mid != nullptr) {
            mid->setup_saveable_settings();
            register_child(mid);
        }
    }
};

void test_deep_nesting_with_scopes() {
    DeepLeafHost leaf;
    DeepMidHost mid(&leaf);
    DeepRootHost root(&mid);
    root.setup_saveable_settings();

    // Load project-scoped value
    bool project_ok = load_path_line(&root, "deepmid~deepleaf~value_project=99", SL_SCOPE_PROJECT);
    TEST_ASSERT_TRUE(project_ok);
    TEST_ASSERT_EQUAL_INT(99, leaf.value_project);

    // Try loading scene value with wrong scope (should fail)
    bool project_scene_fail = load_path_line(&root, "deepmid~deepleaf~value_scene=77", SL_SCOPE_PROJECT);
    TEST_ASSERT_FALSE(project_scene_fail);
    TEST_ASSERT_EQUAL_INT(10, leaf.value_scene); // unchanged

    // Load scene value with correct scope
    bool scene_ok = load_path_line(&root, "deepmid~deepleaf~value_scene=77", SL_SCOPE_SCENE);
    TEST_ASSERT_TRUE(scene_ok);
    TEST_ASSERT_EQUAL_INT(77, leaf.value_scene);
}

// Test pattern: Verify all settings are saved correctly in recursive save
void test_recursive_save_all_types() {
    MultiSettingHost multi;
    multi.setup_saveable_settings();

    std::vector<std::string> lines;
    char prefix[1] = {0};
    multi.save_recursive(prefix, 0, collect_line_cb, &lines, SL_SCOPE_ALL);

    TEST_ASSERT_EQUAL_INT(5, lines.size());

    // Verify we captured settings for all types
    bool has_tempo = false, has_bpm = false, has_note = false, has_enabled = false, has_velocity = false;
    for (const auto& line : lines) {
        if (line.find("tempo=") == 0) has_tempo = true;
        if (line.find("bpm=") == 0) has_bpm = true;
        if (line.find("midi_note=") == 0) has_note = true;
        if (line.find("enabled=") == 0) has_enabled = true;
        if (line.find("velocity=") == 0) has_velocity = true;
    }

    TEST_ASSERT_TRUE(has_tempo);
    TEST_ASSERT_TRUE(has_bpm);
    TEST_ASSERT_TRUE(has_note);
    TEST_ASSERT_TRUE(has_enabled);
    TEST_ASSERT_TRUE(has_velocity);
}

// Test pattern: Scope filtering on save
void test_scope_filtering_on_save() {
    MultiScopeHost host;
    host.setup_saveable_settings();

    // Save with SYSTEM scope - should only get SYSTEM settings
    std::vector<std::string> system_lines;
    char prefix[1] = {0};
    host.save_recursive(prefix, 0, collect_line_cb, &system_lines, SL_SCOPE_SYSTEM);
    TEST_ASSERT_EQUAL_INT(1, system_lines.size());
    TEST_ASSERT_EQUAL_STRING("calibration=100", system_lines[0].c_str());

    // Save with PROJECT scope
    std::vector<std::string> project_lines;
    host.save_recursive(prefix, 0, collect_line_cb, &project_lines, SL_SCOPE_PROJECT);
    TEST_ASSERT_EQUAL_INT(1, project_lines.size());
    TEST_ASSERT_EQUAL_STRING("tempo=120", project_lines[0].c_str());

    // Save with SCENE scope
    std::vector<std::string> scene_lines;
    host.save_recursive(prefix, 0, collect_line_cb, &scene_lines, SL_SCOPE_SCENE);
    TEST_ASSERT_EQUAL_INT(1, scene_lines.size());
    TEST_ASSERT_EQUAL_STRING("volume=64", scene_lines[0].c_str());

    // Save with ALL scopes
    std::vector<std::string> all_lines;
    host.save_recursive(prefix, 0, collect_line_cb, &all_lines, SL_SCOPE_ALL);
    TEST_ASSERT_EQUAL_INT(3, all_lines.size());
}

// Test pattern: Load all data types from formatted strings
void test_load_formatted_strings() {
    MultiSettingHost host;
    host.setup_saveable_settings();

    // Complex formatted string with special characters and values
    load_path_line(&host, "tempo=250");
    load_path_line(&host, "bpm=99.99");
    load_path_line(&host, "midi_note=1");
    load_path_line(&host, "velocity=127");

    TEST_ASSERT_EQUAL_INT(250, host.tempo);
    TEST_ASSERT_EQUAL_FLOAT(99.99f, host.bpm);
    TEST_ASSERT_EQUAL_INT(1, host.midi_note);
    TEST_ASSERT_EQUAL_INT(127, host.velocity);
}

// Custom Setting Type Test: MIDI Note Array (from seqlib)
// Simulates SaveableMIDINoteArraySetting behavior: stores MIDI notes as individual bytes
class MIDINoteArrayHost : public SHStorage<0, 4> {
public:
    uint8_t note1 = 60;   // C4
    uint8_t note2 = 64;   // E4
    uint8_t note3 = 67;   // G4
    uint8_t note_off = 0xff;  // NOTE_OFF value

    MIDINoteArrayHost() {
        set_path_segment("notearray");
    }

    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<uint8_t>("note1", "MIDINoteArrayHost", &note1), SL_SCOPE_ALL);
        register_setting(new LSaveableSetting<uint8_t>("note2", "MIDINoteArrayHost", &note2), SL_SCOPE_ALL);
        register_setting(new LSaveableSetting<uint8_t>("note3", "MIDINoteArrayHost", &note3), SL_SCOPE_ALL);
        register_setting(new LSaveableSetting<uint8_t>("note_off", "MIDINoteArrayHost", &note_off), SL_SCOPE_ALL);
    }
};

void test_midi_note_array_encoding() {
    MIDINoteArrayHost host;
    host.setup_saveable_settings();

    // Test round-trip with MIDI notes
    load_path_line(&host, "note1=60");
    load_path_line(&host, "note2=64");
    load_path_line(&host, "note3=67");
    load_path_line(&host, "note_off=255");

    TEST_ASSERT_EQUAL_INT(60, host.note1);
    TEST_ASSERT_EQUAL_INT(64, host.note2);
    TEST_ASSERT_EQUAL_INT(67, host.note3);
    TEST_ASSERT_EQUAL_INT(255, host.note_off);
}

// Custom Setting Type Test: Grid with Offset Encoding (from midihelpers Arranger)
// Simulates SaveableSectionGridSetting: uses offset encoding for negative values
class GridHost : public SHStorage<0, 3> {
public:
    uint8_t degree = 0;      // 0-6 (scale degree)
    uint8_t chord_type = 0;  // 0-3 (maj, min, dim, aug)
    int8_t offset = -2;      // Negative offset for transposition

    GridHost() {
        set_path_segment("grid");
    }

    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<uint8_t>("degree", "GridHost", &degree), SL_SCOPE_PROJECT);
        register_setting(new LSaveableSetting<uint8_t>("type", "GridHost", &chord_type), SL_SCOPE_PROJECT);
        register_setting(new LSaveableSetting<int8_t>("offset", "GridHost", &offset), SL_SCOPE_PROJECT);
    }
};

void test_grid_with_offset_encoding() {
    GridHost host;
    host.setup_saveable_settings();

    // Load grid chord data
    load_path_line(&host, "degree=2", SL_SCOPE_PROJECT);
    load_path_line(&host, "type=1", SL_SCOPE_PROJECT);
    TEST_ASSERT_EQUAL_INT(2, host.degree);
    TEST_ASSERT_EQUAL_INT(1, host.chord_type);

    // Load negative offset
    load_path_line(&host, "offset=-5", SL_SCOPE_PROJECT);
    TEST_ASSERT_EQUAL_INT(-5, host.offset);

    // Verify grid doesn't load at wrong scope
    bool scene_fail = load_path_line(&host, "degree=3", SL_SCOPE_SCENE);
    TEST_ASSERT_FALSE(scene_fail);
    TEST_ASSERT_EQUAL_INT(2, host.degree);
}

// Custom Setting Type Test: Output Index/Name (from seqlib)
// Simulates LOutputSaveableSetting: uses callback function to resolve names
class OutputCallbackHost : public SHStorage<0, 2> {
public:
    int output_index = 0;
    bool output_enabled = true;

    // Simulate a function callback that maps index to name
    static const char* get_output_name(int idx) {
        static const char* names[] = {"Main", "Alt", "Sub", "CV1", "CV2"};
        if (idx >= 0 && idx < 5) return names[idx];
        return "Unknown";
    }

    OutputCallbackHost() {
        set_path_segment("output");
    }

    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("output_index", "OutputCallbackHost", &output_index), SL_SCOPE_ALL);
        register_setting(new LSaveableSetting<bool>("enabled", "OutputCallbackHost", &output_enabled), SL_SCOPE_ALL);
    }
};

void test_output_name_callback() {
    OutputCallbackHost host;
    host.setup_saveable_settings();

    // Test that output indices map to meaningful names
    TEST_ASSERT_EQUAL_STRING("Main", OutputCallbackHost::get_output_name(0));
    TEST_ASSERT_EQUAL_STRING("Alt", OutputCallbackHost::get_output_name(1));
    TEST_ASSERT_EQUAL_STRING("CV1", OutputCallbackHost::get_output_name(3));

    // Load different output indices
    load_path_line(&host, "output_index=2");
    TEST_ASSERT_EQUAL_INT(2, host.output_index);
    TEST_ASSERT_EQUAL_STRING("Sub", OutputCallbackHost::get_output_name(host.output_index));

    load_path_line(&host, "output_index=4");
    TEST_ASSERT_EQUAL_INT(4, host.output_index);
    TEST_ASSERT_EQUAL_STRING("CV2", OutputCallbackHost::get_output_name(host.output_index));

    load_path_line(&host, "enabled=0");
    TEST_ASSERT_FALSE(host.output_enabled);
}

// Integration Test: Realistic hierarchy from Microlidian architecture
// Simulates: SettingsRoot → Conductor → ChordPlayer (with grid) → various settings
class ConductorSimHost : public SHStorage<0, 4> {
public:
    int tempo = 120;
    int time_signature = 4;  // beats per measure
    int scale = 0;           // C major
    bool follow_clock = true;

    ConductorSimHost() {
        set_path_segment("conductor");
    }

    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("tempo", "ConductorSimHost", &tempo), SL_SCOPE_PROJECT);
        register_setting(new LSaveableSetting<int>("time_sig", "ConductorSimHost", &time_signature), SL_SCOPE_PROJECT);
        register_setting(new LSaveableSetting<int>("scale", "ConductorSimHost", &scale), SL_SCOPE_PROJECT);
        register_setting(new LSaveableSetting<bool>("follow_clock", "ConductorSimHost", &follow_clock), SL_SCOPE_PROJECT);
    }
};

class ChordPlayerSimHost : public SHStorage<1, 2> {
public:
    GridHost* grid = nullptr;
    int inversion = 0;

    ChordPlayerSimHost(GridHost* g) : grid(g) {
        set_path_segment("chordplayer");
    }

    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("inversion", "ChordPlayerSimHost", &inversion), SL_SCOPE_SCENE);
        if (grid != nullptr) {
            grid->setup_saveable_settings();
            register_child(grid);
        }
    }
};

class RootSimHost : public SHStorage<2, 2> {
public:
    ConductorSimHost* conductor = nullptr;
    ChordPlayerSimHost* player = nullptr;

    RootSimHost(ConductorSimHost* c, ChordPlayerSimHost* p) : conductor(c), player(p) {
        set_path_segment("root");
    }

    void setup_saveable_settings() override {
        if (conductor != nullptr) {
            conductor->setup_saveable_settings();
            register_child(conductor);
        }
        if (player != nullptr) {
            player->setup_saveable_settings();
            register_child(player);
        }
    }
};

void test_realistic_multi_component_hierarchy() {
    GridHost grid;
    ConductorSimHost conductor;
    ChordPlayerSimHost player(&grid);
    RootSimHost root(&conductor, &player);
    root.setup_saveable_settings();

    // Load settings at different scopes
    bool project_tempo = load_path_line(&root, "conductor~tempo=140", SL_SCOPE_PROJECT);
    TEST_ASSERT_TRUE(project_tempo);
    TEST_ASSERT_EQUAL_INT(140, conductor.tempo);

    bool project_grid = load_path_line(&root, "chordplayer~grid~degree=3", SL_SCOPE_PROJECT);
    TEST_ASSERT_TRUE(project_grid);
    TEST_ASSERT_EQUAL_INT(3, grid.degree);

    bool scene_inversion = load_path_line(&root, "chordplayer~inversion=2", SL_SCOPE_SCENE);
    TEST_ASSERT_TRUE(scene_inversion);
    TEST_ASSERT_EQUAL_INT(2, player.inversion);

    // Verify scope isolation: scene inversion shouldn't load at project scope
    bool scene_inversion_fail = load_path_line(&root, "chordplayer~inversion=1", SL_SCOPE_PROJECT);
    TEST_ASSERT_FALSE(scene_inversion_fail);
    TEST_ASSERT_EQUAL_INT(2, player.inversion);
}

// Edge case: Very deep nesting (stress test)
class Level4Host : public SHStorage<0, 1> {
public:
    int value = 4;
    Level4Host() { set_path_segment("l4"); }
    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("val", "Level4Host", &value), SL_SCOPE_ALL);
    }
};

class Level3Host : public SHStorage<1, 1> {
public:
    Level4Host* l4 = nullptr;
    int value = 3;
    Level3Host(Level4Host* l) : l4(l) { set_path_segment("l3"); }
    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("val", "Level3Host", &value), SL_SCOPE_ALL);
        if (l4) { l4->setup_saveable_settings(); register_child(l4); }
    }
};

class Level2Host : public SHStorage<1, 1> {
public:
    Level3Host* l3 = nullptr;
    int value = 2;
    Level2Host(Level3Host* l) : l3(l) { set_path_segment("l2"); }
    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("val", "Level2Host", &value), SL_SCOPE_ALL);
        if (l3) { l3->setup_saveable_settings(); register_child(l3); }
    }
};

class Level1Host : public SHStorage<1, 1> {
public:
    Level2Host* l2 = nullptr;
    Level1Host(Level2Host* l) : l2(l) { set_path_segment("l1"); }
    void setup_saveable_settings() override {
        if (l2) { l2->setup_saveable_settings(); register_child(l2); }
    }
};

void test_deeply_nested_structure() {
    Level4Host l4;
    Level3Host l3(&l4);
    Level2Host l2(&l3);
    Level1Host l1(&l2);
    l1.setup_saveable_settings();

    // Load deeply nested value: l1~l2~l3~l4~val=99
    bool deep_load = load_path_line(&l1, "l1~l2~l3~l4~val=99", SL_SCOPE_ALL);
    TEST_ASSERT_TRUE(deep_load);
    TEST_ASSERT_EQUAL_INT(99, l4.value);

    // Save and verify structure
    std::vector<std::string> lines;
    char prefix[1] = {0};
    l1.save_recursive(prefix, 0, collect_line_cb, &lines, SL_SCOPE_ALL);
    TEST_ASSERT_TRUE(lines.size() >= 3);  // Should have at least l2, l3, l4 values
}

void test_snapshot_set_host_capture_diff_and_restore() {
    SingleIntHost host;
    host.setup_saveable_settings();

    SL_SnapshotSet baseline;
    TEST_ASSERT_TRUE(baseline.capture_host(&host, SL_SCOPE_ALL));
    TEST_ASSERT_EQUAL_UINT(1, baseline.size());

    host.value = 42;
    SL_SnapshotSet live;
    TEST_ASSERT_TRUE(live.capture_host(&host, SL_SCOPE_ALL));

    SL_SnapshotSet diff;
    TEST_ASSERT_TRUE(diff.replace_with_diff(baseline, live));
    TEST_ASSERT_EQUAL_UINT(1, diff.size());

    host.value = 99;
    TEST_ASSERT_TRUE(diff.apply_strict());
    TEST_ASSERT_EQUAL_INT(42, host.value);

    TEST_ASSERT_TRUE(baseline.apply_strict());
    TEST_ASSERT_EQUAL_INT(3, host.value);
}

// one setting a scene saves too, one that only clips keep (like a variation that changes by itself)
class ClipScopeHost : public SHStorage<1, 2> {
public:
    int sound = 1;
    int evolving = 5;
    ClipScopeHost() { set_path_segment("clip"); }
    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("sound", "ClipScopeHost", &sound), SL_SCOPE_SCENE | SL_SCOPE_CLIP);
        register_setting(new LSaveableSetting<int>("evolving", "ClipScopeHost", &evolving), SL_SCOPE_CLIP);
    }
};

void test_snapshot_set_matches_live_by_scope() {
    ClipScopeHost host;
    host.setup_saveable_settings();

    SL_SnapshotSet clip;
    TEST_ASSERT_TRUE(clip.capture_host(&host, SL_SCOPE_CLIP));
    TEST_ASSERT_EQUAL_UINT(2, clip.size());
    TEST_ASSERT_TRUE(clip.matches_live());

    // a clip-only setting changes: only noticed when it's in the scope asked about
    host.evolving = 6;
    TEST_ASSERT_FALSE(clip.matches_live());
    TEST_ASSERT_TRUE(clip.matches_live(SL_SCOPE_SCENE));

    // a scene setting changes: noticed
    host.sound = 2;
    TEST_ASSERT_FALSE(clip.matches_live(SL_SCOPE_SCENE));

    // put back: matches again
    TEST_ASSERT_TRUE(clip.apply_strict());
    TEST_ASSERT_TRUE(clip.matches_live());
}

static void collect_snapshot_line(const char* line, void* context) {
    static_cast<std::vector<std::string>*>(context)->push_back(line);
}

class TextChildHost : public SHStorage<0, 2> {
public:
    int value = 4;
    uint8_t steps[4] = {1, 2, 3, 250};
    TextChildHost() { set_path_segment("child"); }
    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("val", "TextChildHost", &value), SL_SCOPE_ALL);
        register_setting(new SaveableByteArraySetting<uint8_t>("steps", "TextChildHost", steps, 4), SL_SCOPE_ALL);
    }
};

class TextRootHost : public SHStorage<1, 1> {
public:
    TextChildHost child;
    int value = 2;
    TextRootHost() { set_path_segment("root"); }
    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("val", "TextRootHost", &value), SL_SCOPE_ALL);
        child.setup_saveable_settings();
        register_child(&child);
    }
};

// a clip saved as text and read back: same paths as a save file, values restored only when applied
void test_snapshot_set_text_round_trip() {
    TextRootHost root;
    root.setup_saveable_settings();

    SL_SnapshotSet clip;
    TEST_ASSERT_TRUE(clip.capture_host(&root, SL_SCOPE_ALL));
    std::vector<std::string> lines;
    TEST_ASSERT_TRUE(clip.write_lines(&root, collect_snapshot_line, &lines));
    TEST_ASSERT_EQUAL_UINT(3, lines.size());
    TEST_ASSERT_EQUAL_STRING("val=2", lines[0].c_str());
    TEST_ASSERT_EQUAL_STRING("child~steps=010203fa", lines[2].c_str());

    // the same lines as a save file of the tree would have
    std::vector<std::string> saved;
    char prefix[1] = {0};
    root.save_recursive(prefix, 0, collect_line_cb, &saved, SL_SCOPE_ALL);
    TEST_ASSERT_EQUAL_UINT(saved.size(), lines.size());
    for (size_t index = 0; index < lines.size(); ++index)
        TEST_ASSERT_EQUAL_STRING(saved[index].c_str(), lines[index].c_str());

    // read back, plus a comment and a line for a setting that doesn't exist
    root.value = 20;
    root.child.value = 40;
    root.child.steps[0] = 9;
    std::vector<const char*> text;
    text.push_back("# a comment");
    for (const std::string& line : lines)
        text.push_back(line.c_str());
    text.push_back("child~gone=5");
    SL_SnapshotSet loaded;
    size_t skipped = 99;
    TEST_ASSERT_TRUE(loaded.capture_text(&root, text.data(), text.size(), SL_SCOPE_ALL, &skipped));
    TEST_ASSERT_EQUAL_UINT(3, loaded.size());
    TEST_ASSERT_EQUAL_UINT(1, skipped);
    TEST_ASSERT_EQUAL_INT(20, root.value);	// reading it back changed nothing live
    TEST_ASSERT_FALSE(loaded.matches_live());

    TEST_ASSERT_TRUE(loaded.apply_strict());
    TEST_ASSERT_EQUAL_INT(2, root.value);
    TEST_ASSERT_EQUAL_INT(4, root.child.value);
    TEST_ASSERT_EQUAL_UINT8(1, root.child.steps[0]);
    TEST_ASSERT_EQUAL_UINT8(250, root.child.steps[3]);
    TEST_ASSERT_TRUE(clip.matches_live());

    // a line saved under an old name loads once the project's renamer changes it
    const char* old_lines[] = {"oldchild~val=77"};
    TEST_ASSERT_TRUE(loaded.capture_text(&root, old_lines, 1, SL_SCOPE_ALL, &skipped));
    TEST_ASSERT_EQUAL_UINT(1, skipped);
    sl_set_line_renamer([](const char* line, char* out, size_t out_size) -> bool {
        if (strncmp(line, "oldchild~", 9) != 0) return false;
        snprintf(out, out_size, "child~%s", line + 9);
        return true;
    });
    TEST_ASSERT_TRUE(loaded.capture_text(&root, old_lines, 1, SL_SCOPE_ALL, &skipped));
    sl_set_line_renamer(nullptr);
    TEST_ASSERT_EQUAL_UINT(0, skipped);
    TEST_ASSERT_TRUE(loaded.apply_strict());
    TEST_ASSERT_EQUAL_INT(77, root.child.value);
}

void test_direct_scalar_and_byte_array_snapshots() {
    int value = 10;
    int notifications = 0;
    LSaveableSetting<int> setting(
        "value", "SnapshotHost", &value,
        [&notifications, &value](int next) { value = next; ++notifications; },
        [&value]() -> int { return value; }
    );

    unsigned char scalar_storage[sizeof(int)] = {};
    SL_SnapshotValue scalar_snapshot;
    scalar_snapshot.bytes = scalar_storage;
    scalar_snapshot.capacity = sizeof(scalar_storage);
    TEST_ASSERT_TRUE(setting.capture_snapshot(scalar_snapshot));
    TEST_ASSERT_TRUE(setting.snapshot_matches(scalar_snapshot));

    setting.setter(42);
    TEST_ASSERT_FALSE(setting.snapshot_matches(scalar_snapshot));

    unsigned char prepared_storage[sizeof(int)] = {};
    SL_PreparedValue prepared;
    prepared.bytes = prepared_storage;
    prepared.capacity = sizeof(prepared_storage);
    TEST_ASSERT_TRUE(setting.prepare_snapshot_value(scalar_snapshot, prepared));
    setting.commit_snapshot_value(prepared);
    TEST_ASSERT_EQUAL_INT(10, value);
    TEST_ASSERT_EQUAL_INT(2, notifications);

    uint8_t bytes[4] = {1, 2, 3, 4};
    SaveableByteArraySetting<uint8_t> array_setting("bytes", "SnapshotHost", bytes, 4);
    unsigned char array_storage[4] = {};
    SL_SnapshotValue array_snapshot;
    array_snapshot.bytes = array_storage;
    array_snapshot.capacity = sizeof(array_storage);
    TEST_ASSERT_TRUE(array_setting.capture_snapshot(array_snapshot));

    bytes[0] = 9;
    TEST_ASSERT_FALSE(array_setting.snapshot_matches(array_snapshot));

    unsigned char array_prepared_storage[4] = {};
    SL_PreparedValue array_prepared;
    array_prepared.bytes = array_prepared_storage;
    array_prepared.capacity = sizeof(array_prepared_storage);
    TEST_ASSERT_TRUE(array_setting.prepare_snapshot_value(array_snapshot, array_prepared));
    array_setting.commit_snapshot_value(array_prepared);
    TEST_ASSERT_EQUAL_UINT8(1, bytes[0]);
}

// apply_strict: two owners (each told once), a scalar and an array, one allocation for the apply;
// and a value that can't be applied leaves everything as it was
static int strict_allocations = 0;
static void* strict_alloc(size_t size) { ++strict_allocations; return malloc(size); }
static void strict_free(void* memory) { free(memory); }

class StrictLeaf : public SHStorage<0, 2> {
public:
    int value = 1;
    uint8_t bytes[5] = {1, 2, 3, 4, 5};
    int notifications = 0;
    StrictLeaf(const char* name) { set_path_segment(name); }
    void setup_saveable_settings() override {
        register_setting(new LSaveableSetting<int>("value", "StrictLeaf", &value), SL_SCOPE_ALL);
        register_setting(new SaveableByteArraySetting<uint8_t>("bytes", "StrictLeaf", bytes, 5), SL_SCOPE_ALL);
    }
    void on_after_load() override { ++notifications; }
};

class StrictRoot : public SHStorage<2, 0> {
public:
    StrictLeaf first{"first"};
    StrictLeaf second{"second"};
    StrictRoot() { set_path_segment("root"); }
    void setup_saveable_settings() override {
        first.setup_saveable_settings();
        second.setup_saveable_settings();
        register_child(&first);
        register_child(&second);
    }
};

void test_snapshot_set_apply_strict_owners_and_one_allocation() {
    StrictRoot root;
    root.setup_saveable_settings();

    SL_SnapshotSet clip(strict_alloc, strict_free);
    TEST_ASSERT_TRUE(clip.capture_host(&root, SL_SCOPE_ALL));
    TEST_ASSERT_EQUAL_UINT(4, clip.size());

    root.first.value = 10;
    root.second.value = 20;
    root.second.bytes[4] = 50;
    strict_allocations = 0;
    TEST_ASSERT_TRUE(clip.apply_strict());
    TEST_ASSERT_EQUAL_INT(1, strict_allocations);
    TEST_ASSERT_EQUAL_INT(1, root.first.value);
    TEST_ASSERT_EQUAL_INT(1, root.second.value);
    TEST_ASSERT_EQUAL_UINT8(5, root.second.bytes[4]);
    TEST_ASSERT_EQUAL_INT(1, root.first.notifications);
    TEST_ASSERT_EQUAL_INT(1, root.second.notifications);

    // the last value can't be applied: nothing changes, nobody is told
    root.first.value = 10;
    static_cast<SaveableByteArraySetting<uint8_t>*>(clip.entries[3].setting)->data = nullptr;
    TEST_ASSERT_FALSE(clip.apply_strict());
    TEST_ASSERT_EQUAL_INT(10, root.first.value);
    TEST_ASSERT_EQUAL_INT(1, root.first.notifications);
}

// A save can write another value for a setting; the live one doesn't change
static SaveableSettingBase* replaced_setting = nullptr;

void test_save_value_replaces_the_live_one() {
    StrictRoot root;
    root.setup_saveable_settings();
    root.first.value = 10;
    root.second.value = 20;
    replaced_setting = root.first.settings[0].setting;

    static std::string saved;
    const auto save = [&root]() {
        saved.clear();
        char prefix[1] = {0};
        root.save_recursive(prefix, 0, [](const char* line) { saved += line; saved += '\n'; }, SL_SCOPE_ALL);
    };
    save();
    const std::string live = saved;
    TEST_ASSERT_TRUE(live.find("=10\n") != std::string::npos);

    sl_set_save_value([](ISaveableSettingHost*, SaveableSettingBase* setting, char* out, size_t out_size) -> bool {
        if (setting != replaced_setting) return false;
        snprintf(out, out_size, "%s=99", setting->label);
        return true;
    });
    save();
    TEST_ASSERT_TRUE(saved.find("=99\n") != std::string::npos);
    TEST_ASSERT_TRUE(saved.find("=10\n") == std::string::npos);
    TEST_ASSERT_TRUE(saved.find("=20\n") != std::string::npos);
    TEST_ASSERT_EQUAL_INT(10, root.first.value);

    // true with nothing written: left out, and only that one
    sl_set_save_value([](ISaveableSettingHost*, SaveableSettingBase* setting, char*, size_t) -> bool {
        return setting == replaced_setting;
    });
    save();
    TEST_ASSERT_TRUE(saved.find("=10\n") == std::string::npos);
    TEST_ASSERT_TRUE(saved.find("=20\n") != std::string::npos);
    TEST_ASSERT_EQUAL_INT((int)live.size(), (int)(saved.size() + live.find('\n') + 1));

    sl_set_save_value(nullptr);
    save();
    TEST_ASSERT_TRUE(saved == live);
}

// Unity calls these around each test. MinGW needs them to exist.
void setUp() {}
void tearDown() {}

int main(int argc, char** argv) {
    UNITY_BEGIN();
    RUN_TEST(test_lsaveable_round_trip);
    RUN_TEST(test_scope_filtering_on_load);
    RUN_TEST(test_changeset_preview_apply_undo);
    RUN_TEST(test_snapshot_set_host_capture_diff_and_restore);
    RUN_TEST(test_snapshot_set_matches_live_by_scope);
    RUN_TEST(test_snapshot_set_apply_strict_owners_and_one_allocation);
    RUN_TEST(test_snapshot_set_text_round_trip);
    RUN_TEST(test_save_value_replaces_the_live_one);
    RUN_TEST(test_direct_scalar_and_byte_array_snapshots);
    RUN_TEST(test_three_level_nested_route_and_round_trip);
    RUN_TEST(test_multiple_settings_per_host);
    RUN_TEST(test_negative_value_round_trip);
    RUN_TEST(test_multiple_scope_filtering);
    RUN_TEST(test_deep_nesting_with_scopes);
    RUN_TEST(test_recursive_save_all_types);
    RUN_TEST(test_scope_filtering_on_save);
    RUN_TEST(test_load_formatted_strings);
    RUN_TEST(test_midi_note_array_encoding);
    RUN_TEST(test_grid_with_offset_encoding);
    RUN_TEST(test_output_name_callback);
    RUN_TEST(test_realistic_multi_component_hierarchy);
    RUN_TEST(test_deeply_nested_structure);
    return UNITY_END();
}
