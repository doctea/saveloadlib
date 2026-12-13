// saveload_settings_nostd.h
#pragma once
#include <Arduino.h>
#include "saveloadlib.h" // SaveableSettingBase, ISaveableSettingHost, sl_fnv1a_16, etc.
#include "functional-vlpp.h"
#include <cerrno>
#include <cmath>
#include <limits>
#include <type_traits>

// ---------------------------------------------------------------------------
// Minimal type traits (no std:: / <type_traits> required)
// ---------------------------------------------------------------------------
template<typename A, typename B> struct sl_is_same          { static constexpr bool value = false; };
template<typename A>             struct sl_is_same<A, A>    { static constexpr bool value = true;  };

template<typename T> struct sl_is_integral                  { static constexpr bool value = false; };
template<> struct sl_is_integral<bool>                      { static constexpr bool value = true; };
template<> struct sl_is_integral<char>                      { static constexpr bool value = true; };
template<> struct sl_is_integral<signed char>               { static constexpr bool value = true; };
template<> struct sl_is_integral<unsigned char>             { static constexpr bool value = true; };
template<> struct sl_is_integral<short>                     { static constexpr bool value = true; };
template<> struct sl_is_integral<unsigned short>            { static constexpr bool value = true; };
template<> struct sl_is_integral<int>                       { static constexpr bool value = true; };
template<> struct sl_is_integral<unsigned int>              { static constexpr bool value = true; };
template<> struct sl_is_integral<long>                      { static constexpr bool value = true; };
template<> struct sl_is_integral<unsigned long>             { static constexpr bool value = true; };
template<> struct sl_is_integral<long long>                 { static constexpr bool value = true; };
template<> struct sl_is_integral<unsigned long long>        { static constexpr bool value = true; };

template<typename T> struct sl_is_floating_point            { static constexpr bool value = false; };
template<> struct sl_is_floating_point<float>               { static constexpr bool value = true; };
template<> struct sl_is_floating_point<double>              { static constexpr bool value = true; };
template<> struct sl_is_floating_point<long double>         { static constexpr bool value = true; };
// ---------------------------------------------------------------------------

#if __cplusplus >= 201703L
// ---------------------------------------------------------------------------
// C++17 path: use if constexpr for compact, readable dispatch
// ---------------------------------------------------------------------------

template<typename T>
static inline T sl_parse_from_cstr(const char* s) {
    if constexpr (sl_is_same<T, bool>::value)        { return (atoi(s) != 0); }
    else if constexpr (sl_is_integral<T>::value)     { return (T)atoll(s); }
    else if constexpr (sl_is_floating_point<T>::value){ return (T)atof(s); }
    else if constexpr (__is_enum(T))                 { return (T)(int)atoll(s); }
    else if constexpr (sl_is_same<T, const char*>::value) { return s; }
    else { static_assert(!sl_is_same<T,T>::value, "No parser for this type"); }
}

template<typename T>
static inline void sl_format_to_buf(char* buf, size_t sz, const char* lbl, T v) {
    if constexpr (sl_is_same<T, bool>::value)             { snprintf(buf, sz, "%s=%d",   lbl, v ? 1 : 0); }
    else if constexpr (sl_is_integral<T>::value)          { snprintf(buf, sz, "%s=%lld", lbl, (long long)v); }
    else if constexpr (sl_is_floating_point<T>::value)    { snprintf(buf, sz, "%s=%.6g", lbl, (double)v); }
    else if constexpr (__is_enum(T))                      { snprintf(buf, sz, "%s=%lld", lbl, (long long)v); }
    else if constexpr (sl_is_same<T, const char*>::value) { snprintf(buf, sz, "%s=%s",   lbl, v ? v : ""); }
    else                                                  { snprintf(buf, sz, "%s=0",    lbl); }
}

#else
// ---------------------------------------------------------------------------
// C++14 path: tag-dispatch structs (no if constexpr required)
// ---------------------------------------------------------------------------

// Tag: 0=bool, 1=integral(non-bool), 2=float, 3=enum/other, 4=const char*
template<typename T>
struct sl_type_tag {
    static const int value =
        sl_is_same<T, bool>::value        ? 0 :
        sl_is_integral<T>::value          ? 1 :
        sl_is_floating_point<T>::value    ? 2 :
        sl_is_same<T, const char*>::value ? 4 :
        3; // enum or unrecognised
};

template<typename T, int Tag = sl_type_tag<T>::value> struct sl_parser;
template<typename T> struct sl_parser<T, 0> { static T run(const char* s) { return (T)(atoi(s) != 0); } };
template<typename T> struct sl_parser<T, 1> { static T run(const char* s) { return (T)atoll(s); } };
template<typename T> struct sl_parser<T, 2> { static T run(const char* s) { return (T)atof(s); } };
template<typename T> struct sl_parser<T, 3> { static T run(const char* s) { return (T)(int)atoll(s); } };
template<typename T> struct sl_parser<T, 4> { static T run(const char* s) { return s; } };

template<typename T, int Tag = sl_type_tag<T>::value> struct sl_formatter;
template<typename T> struct sl_formatter<T, 0> {
    static void run(char* buf, size_t sz, const char* lbl, T v) { snprintf(buf, sz, "%s=%d",   lbl, v ? 1 : 0); } };
template<typename T> struct sl_formatter<T, 1> {
    static void run(char* buf, size_t sz, const char* lbl, T v) { snprintf(buf, sz, "%s=%lld", lbl, (long long)v); } };
template<typename T> struct sl_formatter<T, 2> {
    static void run(char* buf, size_t sz, const char* lbl, T v) { snprintf(buf, sz, "%s=%.6g", lbl, (double)v); } };
template<typename T> struct sl_formatter<T, 3> {
    static void run(char* buf, size_t sz, const char* lbl, T v) { snprintf(buf, sz, "%s=%lld", lbl, (long long)v); } };
template<typename T> struct sl_formatter<T, 4> {
    static void run(char* buf, size_t sz, const char* lbl, T v) { snprintf(buf, sz, "%s=%s",   lbl, v ? v : ""); } };

template<typename T>
static inline T sl_parse_from_cstr(const char* s) { return sl_parser<T>::run(s); }

template<typename T>
static inline void sl_format_to_buf(char* buf, size_t sz, const char* lbl, T v) {
    sl_formatter<T>::run(buf, sz, lbl, v);
}

#endif // __cplusplus >= 201703L

template<typename Value>
static inline typename std::enable_if<std::is_integral<Value>::value, bool>::type
sl_parse_prepared(const char* text, Value& result) {
  char* end;
  errno = 0;
  if (std::is_signed<Value>::value) {
    const long long value = strtoll(text, &end, 10);
    if (errno || end == text || *end || value < (std::numeric_limits<Value>::min)()
        || value > (std::numeric_limits<Value>::max)()) return false;
    result = static_cast<Value>(value);
  } else {
    while (*text == ' ' || *text == '\t') ++text;
    if (*text < '0' || *text > '9') return false;
    const unsigned long long value = strtoull(text, &end, 10);
    if (errno || end == text || *end || value > (std::numeric_limits<Value>::max)()) return false;
    result = static_cast<Value>(value);
  }
  return true;
}

template<typename Value>
static inline typename std::enable_if<std::is_floating_point<Value>::value, bool>::type
sl_parse_prepared(const char* text, Value& result) {
  char* end;
  errno = 0;
  const double value = strtod(text, &end);
  if (errno || end == text || *end || !std::isfinite(value)
      || std::fabs(value) > (std::numeric_limits<Value>::max)()) return false;
  result = static_cast<Value>(value);
  return true;
}

template<typename Value>
static inline typename std::enable_if<std::is_enum<Value>::value, bool>::type
sl_parse_prepared(const char* text, Value& result) {
  typename std::underlying_type<Value>::type value;
  if (!sl_parse_prepared(text, value)) return false;
  result = static_cast<Value>(value);
  return true;
}

template<typename Value>
static inline typename std::enable_if<!std::is_arithmetic<Value>::value && !std::is_enum<Value>::value, bool>::type
sl_parse_prepared(const char*, Value&) { return false; }

template<typename Value>
static inline bool sl_prepare_scalar(const char* text, SL_PreparedValue& prepared) {
  Value value;
  if (!sl_parse_prepared(text, value)) return false;
  return prepared.set(value);
}

// callable validity helper (works for vl::Func and raw pointers)
template<typename C>
static inline bool sl_callable_valid(const C& c) {
  // vl::Func has operator bool; raw function pointers compare to nullptr
  return (bool)c;
}

// -------------------- SaveableSetting (member-function based) --------------------
template<class TargetClass, class DataType>
class SaveableSetting : public SaveableSettingBase {
public:
  TargetClass* target = nullptr;
  DataType* variable = nullptr;

  void (TargetClass::*setter_func)(DataType) = nullptr;
  DataType (TargetClass::*getter_func)() = nullptr;

  bool (TargetClass::*is_recall_enabled_func)() = nullptr;
  void (TargetClass::*set_recall_enabled_func)(bool) = nullptr;

  bool recall_enabled = true;

  SaveableSetting(
    const char* lbl,
    const char* category,
    TargetClass* tgt,
    DataType* var,
    bool* variable_recall_enabled = nullptr,
    bool* variable_save_enabled = nullptr,
    void (TargetClass::*setter)(DataType) = nullptr,
    DataType (TargetClass::*getter)() = nullptr,
    bool (TargetClass::*is_recall_enabled)() = nullptr,
    void (TargetClass::*set_recall_enabled)(bool) = nullptr
  ) {
    set_label(lbl);
    set_category(category);
    target = tgt;
    variable = var;
    setter_func = setter;
    getter_func = getter;
    is_recall_enabled_func = is_recall_enabled;
    set_recall_enabled_func = set_recall_enabled;

    if (variable_recall_enabled != nullptr) recall_enabled = *variable_recall_enabled;
  }

  const char* get_line() override {
    DataType v{};
    if (getter_func && target) v = (target->*getter_func)();
    else if (variable) v = *variable;
    sl_format_to_buf(linebuf, sizeof(linebuf), label, v);
    return linebuf;
  }

  bool parse_key_value(const char* key, const char* value) override {
    if (strcmp(key, label) != 0) return false;

    bool can_recall = recall_enabled;
    if (is_recall_enabled_func && target) can_recall = (target->*is_recall_enabled_func)();
    if (!can_recall) return false;

    DataType parsed = sl_parse_from_cstr<DataType>(value);

    if (setter_func && target) {
      (target->*setter_func)(parsed);
      return true;
    } else if (variable) {
      *variable = parsed;
      return true;
    }
    return false;
  }

  bool prepare_value(const char* value, SL_PreparedValue& prepared) override {
    const bool can_recall = is_recall_enabled_func && target ? (target->*is_recall_enabled_func)() : recall_enabled;
    return can_recall && ((setter_func && target) || variable) && sl_prepare_scalar<DataType>(value, prepared);
  }

  void commit_prepared_value(const SL_PreparedValue& prepared) override {
    const DataType value = prepared.get<DataType>();
    if (setter_func && target) (target->*setter_func)(value);
    else *variable = value;
  }

  bool capture_snapshot(SL_SnapshotValue& snapshot) override {
    DataType value{};
    if (getter_func && target) 
      value = (target->*getter_func)();
    else if (variable) 
      value = *variable;
    else 
      return false;
    return snapshot.set(value);
  }

  bool snapshot_matches(const SL_SnapshotValue& snapshot) const override {
    if (snapshot.size != sizeof(DataType)) return false;
    DataType live{};
    if (getter_func && target) 
      live = (target->*getter_func)();
    else if 
      (variable) live = *variable;
    else 
      return false;
    return snapshot.get<DataType>() == live;
  }

  size_t snapshot_size() const override { return sizeof(DataType); }

  bool snapshot_from_text(const char* value, SL_SnapshotValue& snapshot) const override {
    if (!value || !snapshot.bytes) return false;
    SL_PreparedValue prepared{snapshot.bytes, snapshot.capacity};
    if (!sl_prepare_scalar<DataType>(value, prepared)) return false;
    snapshot.size = prepared.size;
    return true;
  }

  bool snapshot_text(const SL_SnapshotValue& snapshot, char* output, size_t output_size) const override {
    if (snapshot.size != sizeof(DataType) || !snapshot.bytes || !output || !output_size) return false;
    sl_format_to_buf(output, output_size, label, snapshot.get<DataType>());
    return true;
  }

  bool prepare_snapshot_value(const SL_SnapshotValue& snapshot, SL_PreparedValue& prepared) override {
    const bool can_recall = is_recall_enabled_func && target
        ? (target->*is_recall_enabled_func)() : recall_enabled;
    if (
        !can_recall 
        || !((setter_func && target) 
        || variable)
        || snapshot.size != sizeof(DataType) 
        || sizeof(DataType) > prepared.capacity
      )
        return false;
    memcpy(prepared.bytes, snapshot.bytes, sizeof(DataType));
    prepared.size = sizeof(DataType);
    return true;
  }

  virtual size_t heap_size() const override { return sizeof(SaveableSetting<TargetClass, DataType>); }

  void set_recall_enabled(bool s) {
    if (set_recall_enabled_func && target) (target->*set_recall_enabled_func)(s);
    else recall_enabled = s;
  }
};

// -------------------- LSaveableSetting (callable-based, uses vl::Func) --------------------
template<typename DataType>
class LSaveableSetting : public SaveableSettingBase {
public:
  using setter_func_t = vl::Func<void(DataType)>;
  using getter_func_t = vl::Func<DataType()>;

  setter_func_t setter;
  getter_func_t getter;

  DataType* variable = nullptr;
  bool recall_enabled = true;

  LSaveableSetting(
    const char* lbl,
    const char* category,
    DataType* var,
    setter_func_t setter_callable = {},
    getter_func_t getter_callable = {}
  ) {
    set_label(lbl);
    set_category(category);
    variable = var;
    setter   = setter_callable;
    getter   = getter_callable;
  }

  const char* get_line() override {
    DataType v{};
    if (sl_callable_valid(getter))  v = getter();
    else if (variable) v = *variable;
    sl_format_to_buf(linebuf, sizeof(linebuf), label, v);
    return linebuf;
  }

  bool parse_key_value(const char* key, const char* value) override {
    if (strcmp(key, label) != 0) return false;
    if (!recall_enabled) return false;

    DataType parsed = sl_parse_from_cstr<DataType>(value);

    if (setter)        { setter(parsed); return true; }
    if (variable)      { *variable = parsed; return true; }

    return false;
  }

  bool prepare_value(const char* value, SL_PreparedValue& prepared) override {
    return recall_enabled && (setter || variable) && sl_prepare_scalar<DataType>(value, prepared);
  }

  void commit_prepared_value(const SL_PreparedValue& prepared) override {
    const DataType value = prepared.get<DataType>();
    if (setter) setter(value);
    else if (variable) *variable = value;
  }

  bool capture_snapshot(SL_SnapshotValue& snapshot) override {
    DataType value{};
    if (sl_callable_valid(getter)) value = getter();
    else if (variable) value = *variable;
    else return false;
    return snapshot.set(value);
  }

  bool snapshot_matches(const SL_SnapshotValue& snapshot) const override {
    if (snapshot.size != sizeof(DataType)) return false;
    DataType live{};
    if (sl_callable_valid(getter)) live = getter();
    else if (variable) live = *variable;
    else return false;
    return snapshot.get<DataType>() == live;
  }

  size_t snapshot_size() const override { return sizeof(DataType); }

  bool snapshot_from_text(const char* value, SL_SnapshotValue& snapshot) const override {
    if (!value || !snapshot.bytes) return false;
    SL_PreparedValue prepared{snapshot.bytes, snapshot.capacity};
    if (!sl_prepare_scalar<DataType>(value, prepared)) return false;
    snapshot.size = prepared.size;
    return true;
  }

  bool snapshot_text(const SL_SnapshotValue& snapshot, char* output, size_t output_size) const override {
    if (snapshot.size != sizeof(DataType) || !snapshot.bytes || !output || !output_size) return false;
    sl_format_to_buf(output, output_size, label, snapshot.get<DataType>());
    return true;
  }

  bool prepare_snapshot_value(const SL_SnapshotValue& snapshot, SL_PreparedValue& prepared) override {
    if (!recall_enabled || !(setter || variable) || snapshot.size != sizeof(DataType)
        || sizeof(DataType) > prepared.capacity)
      return false;
    memcpy(prepared.bytes, snapshot.bytes, sizeof(DataType));
    prepared.size = sizeof(DataType);
    return true;
  }

  virtual size_t heap_size() const override { return sizeof(LSaveableSetting<DataType>); }

  void set_recall_enabled_fn(bool s) { recall_enabled = s; }
};

// -------------------- VarSetting (variable-only, no functors — minimal struct) --------------------
// Use this instead of LSaveableSetting<T> when you only have a variable pointer and no
// setter/getter lambdas.  Saves ~32 bytes per instance by omitting two vl::Func members.
//
// Usage:  register_setting(new VarSetting<float>("density", "MyClass", &this->density));
template<typename DataType>
class VarSetting : public SaveableSettingBase {
public:
  DataType* variable = nullptr;
  bool recall_enabled = true;

  VarSetting(const char* lbl, const char* category, DataType* var) {
    set_label(lbl);
    set_category(category);
    variable = var;
  }

  const char* get_line() override {
    DataType v{};
    if (variable) v = *variable;
    sl_format_to_buf(linebuf, sizeof(linebuf), label, v);
    return linebuf;
  }

  bool parse_key_value(const char* key, const char* value) override {
    if (strcmp(key, label) != 0) return false;
    if (!recall_enabled) return false;
    if (variable) { *variable = sl_parse_from_cstr<DataType>(value); return true; }
    return false;
  }

  bool prepare_value(const char* value, SL_PreparedValue& prepared) override {
    return recall_enabled && variable && sl_prepare_scalar<DataType>(value, prepared);
  }

  void commit_prepared_value(const SL_PreparedValue& prepared) override {
    if (variable) *variable = prepared.get<DataType>();
  }

  bool capture_snapshot(SL_SnapshotValue& snapshot) override {
    return variable && snapshot.set(*variable);
  }

  bool snapshot_matches(const SL_SnapshotValue& snapshot) const override {
    return variable && snapshot.size == sizeof(DataType)
        && snapshot.get<DataType>() == *variable;
  }

  size_t snapshot_size() const override { return sizeof(DataType); }

  bool snapshot_from_text(const char* value, SL_SnapshotValue& snapshot) const override {
    if (!value || !snapshot.bytes) return false;
    SL_PreparedValue prepared{snapshot.bytes, snapshot.capacity};
    if (!sl_prepare_scalar<DataType>(value, prepared)) return false;
    snapshot.size = prepared.size;
    return true;
  }

  bool snapshot_text(const SL_SnapshotValue& snapshot, char* output, size_t output_size) const override {
    if (snapshot.size != sizeof(DataType) || !snapshot.bytes || !output || !output_size) return false;
    sl_format_to_buf(output, output_size, label, snapshot.get<DataType>());
    return true;
  }

  bool prepare_snapshot_value(const SL_SnapshotValue& snapshot, SL_PreparedValue& prepared) override {
    if (!recall_enabled || !variable || snapshot.size != sizeof(DataType)
        || sizeof(DataType) > prepared.capacity)
      return false;
    memcpy(prepared.bytes, snapshot.bytes, sizeof(DataType));
    prepared.size = sizeof(DataType);
    return true;
  }

  virtual size_t heap_size() const override { return sizeof(VarSetting<DataType>); }

  void set_recall_enabled_fn(bool s) { recall_enabled = s; }
};

// -------------------- LSaveablePairSetting (two values serialised as "label=v1,v2") --------------------
// Stores two related values atomically in a single key=value line.
// The setter is called with both values together on load, so only one change
// notification fires (useful for e.g. time signature numerator + denominator).
//
// Line format:  key=v1,v2
//
// Usage example (time signature):
//   register_setting(new LSaveablePairSetting<uint8_t, uint8_t>(
//       "time_sig", "Time Signature",
//       [this](uint8_t num, uint8_t den) { set_time_signature({num, den}); },
//       [this]() -> uint8_t { return get_numerator(); },
//       [this]() -> uint8_t { return get_denominator(); }
//   ), SL_SCOPE_PROJECT | SL_SCOPE_SCENE);
template<typename T1, typename T2>
class LSaveablePairSetting : public SaveableSettingBase {
public:
  using setter_func_t  = vl::Func<void(T1, T2)>;
  using getter1_func_t = vl::Func<T1()>;
  using getter2_func_t = vl::Func<T2()>;

  setter_func_t  setter;
  getter1_func_t getter1;
  getter2_func_t getter2;
  bool recall_enabled = true;

  LSaveablePairSetting(
    const char*    lbl,
    const char*    category,
    setter_func_t  setter_callable,
    getter1_func_t getter1_callable,
    getter2_func_t getter2_callable
  ) {
    set_label(lbl);
    set_category(category);
    setter  = setter_callable;
    getter1 = getter1_callable;
    getter2 = getter2_callable;
  }

  const char* get_line() override {
    T1 v1{}; T2 v2{};
    if (sl_callable_valid(getter1)) v1 = getter1();
    if (sl_callable_valid(getter2)) v2 = getter2();
    // Format each value using the empty-label trick: sl_format_to_buf with ""
    // produces "=<value>", so skip the leading '=' to get just the value string.
    char tmp1[32], tmp2[32];
    sl_format_to_buf(tmp1, sizeof(tmp1), "", v1);
    sl_format_to_buf(tmp2, sizeof(tmp2), "", v2);
    snprintf(linebuf, SL_MAX_LINE, "%s=%s,%s", label, tmp1 + 1, tmp2 + 1);
    return linebuf;
  }

  bool parse_key_value(const char* key, const char* value) override {
    if (strcmp(key, label) != 0) return false;
    if (!recall_enabled) return false;

    // value is "v1,v2" — split on the first comma
    const char* comma = strchr(value, ',');
    if (!comma) return false;

    char buf1[32];
    size_t len1 = (size_t)(comma - value);
    if (len1 >= sizeof(buf1)) len1 = sizeof(buf1) - 1;
    memcpy(buf1, value, len1);
    buf1[len1] = '\0';

    T1 v1 = sl_parse_from_cstr<T1>(buf1);
    T2 v2 = sl_parse_from_cstr<T2>(comma + 1);

    if (sl_callable_valid(setter)) { setter(v1, v2); return true; }
    return false;
  }

  bool capture_snapshot(SL_SnapshotValue& snapshot) override {
    T1 v1{}; T2 v2{};
    if (sl_callable_valid(getter1)) v1 = getter1();
    else return false;
    if (sl_callable_valid(getter2)) v2 = getter2();
    else return false;
    const size_t needed = sizeof(v1) + sizeof(v2);
    if (!snapshot.bytes || needed > snapshot.capacity) return false;
    memcpy(snapshot.bytes, &v1, sizeof(v1));
    memcpy(snapshot.bytes + sizeof(v1), &v2, sizeof(v2));
    snapshot.size = needed;
    return true;
  }

  bool snapshot_matches(const SL_SnapshotValue& snapshot) const override {
    if (snapshot.size != sizeof(T1) + sizeof(T2)) return false;
    T1 v1{}; T2 v2{};
    memcpy(&v1, snapshot.bytes, sizeof(v1));
    memcpy(&v2, snapshot.bytes + sizeof(v1), sizeof(v2));
    return (!sl_callable_valid(getter1) || v1 == getter1())
        && (!sl_callable_valid(getter2) || v2 == getter2());
  }

  size_t snapshot_size() const override { return sizeof(T1) + sizeof(T2); }

  bool snapshot_from_text(const char* value, SL_SnapshotValue& snapshot) const override {
    const size_t needed = sizeof(T1) + sizeof(T2);
    if (!value || !snapshot.bytes || needed > snapshot.capacity) return false;
    const char* comma = strchr(value, ',');
    if (!comma) return false;
    char text1[32];
    size_t length1 = (size_t)(comma - value);
    if (length1 >= sizeof(text1)) return false;
    memcpy(text1, value, length1);
    text1[length1] = '\0';
    const T1 v1 = sl_parse_from_cstr<T1>(text1);
    const T2 v2 = sl_parse_from_cstr<T2>(comma + 1);
    memcpy(snapshot.bytes, &v1, sizeof(v1));
    memcpy(snapshot.bytes + sizeof(v1), &v2, sizeof(v2));
    snapshot.size = needed;
    return true;
  }

  bool snapshot_text(const SL_SnapshotValue& snapshot, char* output, size_t output_size) const override {
    if (!snapshot.bytes || snapshot.size != sizeof(T1) + sizeof(T2)
        || !output || !output_size) return false;
    T1 v1{}; T2 v2{};
    memcpy(&v1, snapshot.bytes, sizeof(v1));
    memcpy(&v2, snapshot.bytes + sizeof(v1), sizeof(v2));
    char text1[32], text2[32];
    sl_format_to_buf(text1, sizeof(text1), "", v1);
    sl_format_to_buf(text2, sizeof(text2), "", v2);
    snprintf(output, output_size, "%s=%s,%s", label, text1 + 1, text2 + 1);
    return true;
  }

  bool prepare_snapshot_value(const SL_SnapshotValue& snapshot, SL_PreparedValue& prepared) override {
    const size_t needed = sizeof(T1) + sizeof(T2);
    if (!recall_enabled || !sl_callable_valid(setter) || snapshot.size != needed
        || needed > prepared.capacity)
      return false;
    memcpy(prepared.bytes, snapshot.bytes, needed);
    prepared.size = needed;
    return true;
  }

  void commit_snapshot_value(const SL_PreparedValue& prepared) override {
    T1 v1{}; T2 v2{};
    memcpy(&v1, prepared.bytes, sizeof(v1));
    memcpy(&v2, prepared.bytes + sizeof(v1), sizeof(v2));
    if (sl_callable_valid(setter)) setter(v1, v2);
  }

  virtual size_t heap_size() const override { return sizeof(LSaveablePairSetting<T1, T2>); }

  void set_recall_enabled_fn(bool s) { recall_enabled = s; }
};

// -------------------- SaveableNibbleArraySetting (fixed-size packed nibble array) --------------------
// Stores an array of small integer values as a compact nibble-encoded hex string.
// Each element is encoded as a single hex character (nibble, values 0..15).
//
// 'offset' is added to the raw value before encoding and subtracted after decoding.
// This allows signed types or values with a sentinel (-1 etc.) to be stored:
//   e.g. int8_t values -1..14 with offset=1 → stored 0..15 ✓
//
// Line format:  key=0af3...   (one hex char per element, no separators)
// Max elements: floor((SL_MAX_LINE - SL_MAX_LABEL - 2) / 1)  ≈ 200 for SL_MAX_LINE=256
//
// Usage example:
//   register_setting(new SaveableNibbleArraySetting<int8_t>(
//       "map", "Gates", map_note_to_gate, MIDI_NUM_NOTES, /*offset=*/1
//   ), false, SL_SCOPE_PROJECT);
template<typename T>
class SaveableNibbleArraySetting : public SaveableSettingBase {
public:
    T*       data;
    uint16_t count;
    int8_t   offset;  // added before encode; subtracted after decode

    SaveableNibbleArraySetting(const char* lbl, const char* cat,
                               T* data_ptr, uint16_t n, int8_t offset_val = 0)
        : data(data_ptr), count(n), offset(offset_val) {
        set_label(lbl);
        set_category(cat ? cat : "");
    }

    const char* get_line() override {
        int pos = snprintf(linebuf, SL_MAX_LINE, "%s=", label);
        for (uint16_t i = 0; i < count && pos < SL_MAX_LINE - 1; i++) {
            int v = (int)data[i] + offset;
            if (v < 0) v = 0;
            if (v > 15) v = 15;
            linebuf[pos++] = "0123456789abcdef"[v & 0xF];
        }
        linebuf[pos] = '\0';
        return linebuf;
    }

    bool parse_key_value(const char* key, const char* value) override {
        if (strcmp(key, label) != 0) return false;
        for (uint16_t i = 0; i < count && value[i]; i++) {
            char nibble[2] = { value[i], '\0' };
            data[i] = (T)((int)strtol(nibble, nullptr, 16) - offset);
        }
        return true;
    }

    bool capture_snapshot(SL_SnapshotValue& snapshot) override {
        const size_t needed = static_cast<size_t>(count) * sizeof(T);
        if (!data || needed > snapshot.capacity) return false;
        return snapshot.set_bytes(reinterpret_cast<const unsigned char*>(data), needed);
    }

    bool snapshot_matches(const SL_SnapshotValue& snapshot) const override {
        const size_t needed = static_cast<size_t>(count) * sizeof(T);
        return data && snapshot.size == needed
            && memcmp(data, snapshot.bytes, needed) == 0;
    }

    bool prepare_snapshot_value(const SL_SnapshotValue& snapshot, SL_PreparedValue& prepared) override {
        const size_t needed = static_cast<size_t>(count) * sizeof(T);
        if (!data || snapshot.size != needed || needed > prepared.capacity) return false;
        memcpy(prepared.bytes, snapshot.bytes, needed);
        prepared.size = needed;
        return true;
    }

    void commit_snapshot_value(const SL_PreparedValue& prepared) override {
        if (!data || prepared.size != static_cast<size_t>(count) * sizeof(T)) return;
        memcpy(data, prepared.bytes, prepared.size);
    }

    size_t snapshot_size() const override {
        return data ? static_cast<size_t>(count) * sizeof(T) : 0;
    }

    bool snapshot_from_text(const char* value, SL_SnapshotValue& snapshot) const override {
        const size_t needed = static_cast<size_t>(count) * sizeof(T);
        if (!value || !snapshot.bytes || needed > snapshot.capacity) return false;
        memset(snapshot.bytes, 0, needed);
        for (uint16_t index = 0; index < count && value[index]; ++index) {
            const char nibble[2] = { value[index], '\0' };
            const T decoded = (T)((int)strtol(nibble, nullptr, 16) - offset);
            memcpy(snapshot.bytes + index * sizeof(T), &decoded, sizeof(T));
        }
        snapshot.size = needed;
        return true;
    }

    bool snapshot_text(const SL_SnapshotValue& snapshot, char* output, size_t output_size) const override {
        const size_t needed = static_cast<size_t>(count) * sizeof(T);
        if (!data || snapshot.size != needed || !snapshot.bytes || !output || !output_size) return false;
        size_t used = snprintf(output, output_size, "%s=", label);
        for (uint16_t index = 0; index < count && used < output_size - 1; ++index) {
            T decoded{};
            memcpy(&decoded, snapshot.bytes + index * sizeof(T), sizeof(T));
            int value = static_cast<int>(decoded) + offset;
            if (value < 0) value = 0;
            if (value > 15) value = 15;
            int written = snprintf(output + used, output_size - used, "%x", value & 0xf);
            if (written > 0) used += static_cast<size_t>(written);
        }
        return true;
    }

    virtual size_t heap_size() const override { return sizeof(SaveableNibbleArraySetting<T>); }
};

template<typename T>
class SaveableByteArraySetting : public SaveableSettingBase {
public:
    T*       data;
    uint16_t count;

    SaveableByteArraySetting(const char* lbl, const char* cat,
                               T* data_ptr, uint16_t n)
        : data(data_ptr), count(n) {
        set_label(lbl);
        set_category(cat ? cat : "");
    }

    const char* get_line() override {
        int pos = snprintf(linebuf, SL_MAX_LINE, "%s=", label);
        for (uint16_t i = 0; i < count && pos < SL_MAX_LINE - 1; i++) {
            int v = (int)data[i];
            if (v < 0) v = 0;
            if (v > 255) v = 255;
            pos += snprintf(linebuf + pos, SL_MAX_LINE - pos, "%02x", v & 0xFF);
        }
        linebuf[pos] = '\0';
        return linebuf;
    }

    bool parse_key_value(const char* key, const char* value) override {
        if (strcmp(key, label) != 0) return false;
        for (uint16_t i = 0; i < count && value[i*2] && value[i*2+1]; i++) {
            char byte_str[3] = { value[i*2], value[i*2+1], '\0' };
            data[i] = (T)strtol(byte_str, nullptr, 16);
        }
        return true;
    }

    bool prepare_value(const char* value, SL_PreparedValue& prepared) override {
      return data && prepared.set_hex_bytes(value, count);
    }

    void commit_prepared_value(const SL_PreparedValue& prepared) override {
      for (uint16_t index = 0; index < count; ++index)
        data[index] = static_cast<T>(prepared.bytes[index]);
    }

    bool capture_snapshot(SL_SnapshotValue& snapshot) override {
        const size_t needed = static_cast<size_t>(count) * sizeof(T);
        if (!data || needed > snapshot.capacity) return false;
        return snapshot.set_bytes(reinterpret_cast<const unsigned char*>(data), needed);
    }

    bool snapshot_matches(const SL_SnapshotValue& snapshot) const override {
        const size_t needed = static_cast<size_t>(count) * sizeof(T);
        return data && snapshot.size == needed
            && memcmp(data, snapshot.bytes, needed) == 0;
    }

    bool prepare_snapshot_value(const SL_SnapshotValue& snapshot, SL_PreparedValue& prepared) override {
        const size_t needed = static_cast<size_t>(count) * sizeof(T);
        if (!data || snapshot.size != needed || needed > prepared.capacity) return false;
        memcpy(prepared.bytes, snapshot.bytes, needed);
        prepared.size = needed;
        return true;
    }

    void commit_snapshot_value(const SL_PreparedValue& prepared) override {
        if (!data || prepared.size != static_cast<size_t>(count) * sizeof(T)) return;
        memcpy(data, prepared.bytes, prepared.size);
    }

    size_t snapshot_size() const override {
        return data ? static_cast<size_t>(count) * sizeof(T) : 0;
    }

    bool snapshot_from_text(const char* value, SL_SnapshotValue& snapshot) const override {
        const size_t needed = static_cast<size_t>(count) * sizeof(T);
        if (!value || !snapshot.bytes || needed > snapshot.capacity) return false;
        memset(snapshot.bytes, 0, needed);
        for (uint16_t index = 0; index < count && value[index * 2] && value[index * 2 + 1]; ++index) {
            const char byte_text[3] = { value[index * 2], value[index * 2 + 1], '\0' };
            const T decoded = (T)strtol(byte_text, nullptr, 16);
            memcpy(snapshot.bytes + index * sizeof(T), &decoded, sizeof(T));
        }
        snapshot.size = needed;
        return true;
    }

    bool snapshot_text(const SL_SnapshotValue& snapshot, char* output, size_t output_size) const override {
        const size_t needed = static_cast<size_t>(count) * sizeof(T);
        if (!data || snapshot.size != needed || !snapshot.bytes || !output || !output_size) return false;
        size_t used = snprintf(output, output_size, "%s=", label);
        for (uint16_t index = 0; index < count && used < output_size - 2; ++index) {
            unsigned char value = snapshot.bytes[index * sizeof(T)];
            int written = snprintf(output + used, output_size - used, "%02x", value);
            if (written > 0) used += static_cast<size_t>(written);
        }
        return true;
    }

    virtual size_t heap_size() const override { return sizeof(SaveableByteArraySetting<T>); }
};