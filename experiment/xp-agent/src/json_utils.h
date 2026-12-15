#ifndef EMLAB_JSON_UTILS_H
#define EMLAB_JSON_UTILS_H

#include "common.h"

namespace emlab {

enum JsonType {
    JSON_NULL = 0,
    JSON_BOOL,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT
};

struct JsonValue {
    JsonType type;
    bool bool_val;
    double num_val;
    std::string str_val;
    std::vector<JsonValue> arr_val;
    std::map<std::string, JsonValue> obj_val;

    JsonValue() : type(JSON_NULL), bool_val(false), num_val(0.0) {}

    static JsonValue MakeNull() { return JsonValue(); }
    static JsonValue MakeBool(bool b) {
        JsonValue v; v.type = JSON_BOOL; v.bool_val = b; return v;
    }
    static JsonValue MakeNumber(double n) {
        JsonValue v; v.type = JSON_NUMBER; v.num_val = n; return v;
    }
    static JsonValue MakeInt(int64_t n) {
        JsonValue v; v.type = JSON_NUMBER; v.num_val = static_cast<double>(n); return v;
    }
    static JsonValue MakeString(const std::string& s) {
        JsonValue v; v.type = JSON_STRING; v.str_val = s; return v;
    }
    static JsonValue MakeArray() {
        JsonValue v; v.type = JSON_ARRAY; return v;
    }
    static JsonValue MakeObject() {
        JsonValue v; v.type = JSON_OBJECT; return v;
    }

    bool HasKey(const std::string& k) const {
        return type == JSON_OBJECT && obj_val.find(k) != obj_val.end();
    }

    const JsonValue* Get(const std::string& k) const {
        if (type != JSON_OBJECT) return NULL;
        std::map<std::string, JsonValue>::const_iterator it = obj_val.find(k);
        if (it == obj_val.end()) return NULL;
        return &it->second;
    }

    std::string GetString(const std::string& k, const std::string& def = "") const {
        const JsonValue* v = Get(k);
        if (!v) return def;
        if (v->type == JSON_STRING) return v->str_val;
        return def;
    }

    double GetNumber(const std::string& k, double def = 0.0) const {
        const JsonValue* v = Get(k);
        if (!v) return def;
        if (v->type == JSON_NUMBER) return v->num_val;
        if (v->type == JSON_STRING && !v->str_val.empty()) return atof(v->str_val.c_str());
        return def;
    }

    int64_t GetInt(const std::string& k, int64_t def = 0) const {
        const JsonValue* v = Get(k);
        if (!v) return def;
        if (v->type == JSON_NUMBER) return static_cast<int64_t>(v->num_val);
        if (v->type == JSON_STRING && !v->str_val.empty()) return _atoi64(v->str_val.c_str());
        return def;
    }

    bool GetBool(const std::string& k, bool def = false) const {
        const JsonValue* v = Get(k);
        if (!v) return def;
        if (v->type == JSON_BOOL) return v->bool_val;
        if (v->type == JSON_NUMBER) return v->num_val != 0.0;
        if (v->type == JSON_STRING) return v->str_val == "true" || v->str_val == "1";
        return def;
    }

    void Set(const std::string& k, const JsonValue& v) {
        type = JSON_OBJECT;
        obj_val[k] = v;
    }

    void Push(const JsonValue& v) {
        type = JSON_ARRAY;
        arr_val.push_back(v);
    }
};

bool ParseJson(const std::string& input, JsonValue& out, std::string& err);
std::string SerializeJson(const JsonValue& val);
std::string JsonEscape(const std::string& s);

std::string Base64Encode(const unsigned char* data, size_t len);
bool Base64Decode(const std::string& encoded, std::vector<unsigned char>& out);

} // namespace emlab

#endif // EMLAB_JSON_UTILS_H
