// saveloadlib: a small tree of settings, printed as path=value lines and loaded back.
//
// A "synth" has a tempo and two "voices"; each object registers its own settings and children,
// and the library turns the whole tree into lines like  Synth~Voice1~level=0.8 .
// It loads from a text buffer rather than a file, so there's no card to set up.
// sl_save_to_file() and sl_load_from_file() do the same with real files.
//
// Libraries: foundling, saveloadlib, Functional-Vlpp (doctea fork), LinkedList.
// Build flags: -DENABLE_STORAGE plus -DENABLE_SD or -DENABLE_LITTLEFS (the library's sources
//              only build with one of them, even when you don't touch files).

#include <Arduino.h>
#include "saveloadlib.h"
#include "saveload_settings.h"

class Voice : public SHStorage<0, 2> {        // no children, two settings
    public:
    float level = 1.0f;
    bool muted = false;

    Voice(const char *name) { set_path_segment(name); }

    void setup_saveable_settings() override {
        ISaveableSettingHost::setup_saveable_settings();
        register_setting(new VarSetting<float>("level", "Voice", &level));
        register_setting(new VarSetting<bool>("muted", "Voice", &muted));
    }
};

class Synth : public SHStorage<2, 1> {        // two children (the voices), one setting
    public:
    float bpm = 120.0f;
    Voice voice1 { "Voice1" }, voice2 { "Voice2" };

    Synth() { set_path_segment("Synth"); }

    void setup_saveable_settings() override {
        ISaveableSettingHost::setup_saveable_settings();
        register_setting(new VarSetting<float>("bpm", "Synth", &bpm));
        register_child(&voice1);
        register_child(&voice2);
    }
};

Synth synth;

void setup() {
    Serial.begin(115200);
    sl_register_and_setup_root(&synth);   // registers the root and sets up the whole tree

    Serial.println("Defaults:");
    sl_print_tree_to_print(&synth, Serial);

    // What a saved file might contain. Paths are relative to the root we load into.
    const char saved[] =
        "bpm=96\n"
        "Voice1~level=0.25\n"
        "Voice2~muted=1\n";
    sl_load_from_buffer_into(&synth, saved, sizeof(saved) - 1);

    Serial.println("After loading:");
    sl_print_tree_to_print(&synth, Serial);
    Serial.printf("bpm is now %.0f, voice 1 level %.2f, voice 2 muted %d\n",
        synth.bpm, synth.voice1.level, (int)synth.voice2.muted);
}

void loop() {}
