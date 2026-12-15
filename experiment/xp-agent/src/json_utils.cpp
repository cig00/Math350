#include "json_utils.h"
#include <ctype.h>
#include <math.h>

namespace emlab {

namespace {

struct Parser {
    const char* s;
    size_t len;
    size_t pos;
    std::string err;

    Parser(const char* str, size_t n) : s(str), len(n), pos(0) {}

    void SkipWs() {
        while (pos < len && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n')) {
            ++pos;
        }
    }

    bool ParseHex4(unsigned int& code) {
        if (pos + 4 > len) return false;
        code = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s[pos++];
            code <<= 4;
            if (c >= '0' && c <= '9') code |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') code |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') code |= (unsigned)(c - 'A' + 10);
            else return false;
        }
        return true;
    }

    static void AppendUtf8(std::string& out, unsigned int cp) {
        if (cp <= 0x7F) {
            out.push_back((char)cp);
        } else if (cp <= 0x7FF) {
            out.push_back((char)(0xC0 | ((cp >> 6) & 0x1F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back((char)(0xE0 | ((cp >> 12) & 0x0F)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            out.push_back((char)(0xF0 | ((cp >> 18) & 0x07)));
            out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
    }

    bool ParseStringRaw(std::string& out) {
        if (pos >= len || s[pos] != '"') {
            err = "Expected '\"'";
            return false;
        }
        ++pos;
        out.clear();
        while (pos < len) {
            char c = s[pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos >= len) { err = "Unterminated escape"; return false; }
                char e = s[pos++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        unsigned int cp = 0;
                        if (!ParseHex4(cp)) { err = "Invalid \\uXXXX escape"; return false; }
                        if (cp >= 0xD800 && cp <= 0xDBFF && pos + 2 <= len && s[pos] == '\\' && s[pos + 1] == 'u') {
                            pos += 2;
                            unsigned int low = 0;
                            if (!ParseHex4(low)) { err = "Invalid UTF-16 surrogate"; return false; }
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                        }
                        AppendUtf8(out, cp);
                        break;
                    }
                    default:
                        err = "Unknown escape sequence";
                        return false;
                }
            } else {
                out.push_back(c);
            }
        }
        err = "Unterminated string";
        return false;
    }

    bool ParseValue(JsonValue& out, int depth) {
        if (depth > 64) { err = "JSON nesting too deep"; return false; }
        SkipWs();
        if (pos >= len) { err = "Unexpected end of JSON"; return false; }
        char c = s[pos];
        if (c == 'n') {
            if (pos + 4 <= len && strncmp(s + pos, "null", 4) == 0) {
                pos += 4;
                out = JsonValue::MakeNull();
                return true;
            }
            err = "Invalid token 'n'";
            return false;
        }
        if (c == 't') {
            if (pos + 4 <= len && strncmp(s + pos, "true", 4) == 0) {
                pos += 4;
                out = JsonValue::MakeBool(true);
                return true;
            }
            err = "Invalid token 't'";
            return false;
        }
        if (c == 'f') {
            if (pos + 5 <= len && strncmp(s + pos, "false", 5) == 0) {
                pos += 5;
                out = JsonValue::MakeBool(false);
                return true;
            }
            err = "Invalid token 'f'";
            return false;
        }
        if (c == '"') {
            std::string str;
            if (!ParseStringRaw(str)) return false;
            out = JsonValue::MakeString(str);
            return true;
        }
        if (c == '[') {
            ++pos;
            out = JsonValue::MakeArray();
            SkipWs();
            if (pos < len && s[pos] == ']') { ++pos; return true; }
            while (pos < len) {
                JsonValue elem;
                if (!ParseValue(elem, depth + 1)) return false;
                out.arr_val.push_back(elem);
                SkipWs();
                if (pos < len && s[pos] == ',') { ++pos; continue; }
                if (pos < len && s[pos] == ']') { ++pos; return true; }
                err = "Expected ',' or ']' in array";
                return false;
            }
            err = "Unterminated array";
            return false;
        }
        if (c == '{') {
            ++pos;
            out = JsonValue::MakeObject();
            SkipWs();
            if (pos < len && s[pos] == '}') { ++pos; return true; }
            while (pos < len) {
                SkipWs();
                std::string key;
                if (!ParseStringRaw(key)) return false;
                SkipWs();
                if (pos >= len || s[pos] != ':') { err = "Expected ':' after key"; return false; }
                ++pos;
                JsonValue val;
                if (!ParseValue(val, depth + 1)) return false;
                out.obj_val[key] = val;
                SkipWs();
                if (pos < len && s[pos] == ',') { ++pos; continue; }
                if (pos < len && s[pos] == '}') { ++pos; return true; }
                err = "Expected ',' or '}' in object";
                return false;
            }
            err = "Unterminated object";
            return false;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            char* endptr = NULL;
            double val = strtod(s + pos, &endptr);
            if (!endptr || endptr == s + pos) {
                err = "Invalid number";
                return false;
            }
            pos = static_cast<size_t>(endptr - s);
            out = JsonValue::MakeNumber(val);
            return true;
        }
        err = "Unexpected character in JSON";
        return false;
    }
};

void SerializeInto(const JsonValue& v, std::string& out) {
    switch (v.type) {
        case JSON_NULL:
            out += "null";
            break;
        case JSON_BOOL:
            out += (v.bool_val ? "true" : "false");
            break;
        case JSON_NUMBER: {
            if (v.num_val != v.num_val || v.num_val * 0.0 != 0.0) {
                out += "null";
            } else {
                double intpart = 0.0;
                if (modf(v.num_val, &intpart) == 0.0 &&
                    v.num_val >= -9007199254740992.0 &&
                    v.num_val <= 9007199254740992.0) {
                    char buf[64];
                    _snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(v.num_val));
                    buf[sizeof(buf) - 1] = '\0';
                    out += buf;
                } else {
                    char buf[64];
                    _snprintf(buf, sizeof(buf), "%.6g", v.num_val);
                    buf[sizeof(buf) - 1] = '\0';
                    out += buf;
                }
            }
            break;
        }
        case JSON_STRING:
            out.push_back('"');
            out += JsonEscape(v.str_val);
            out.push_back('"');
            break;
        case JSON_ARRAY:
            out.push_back('[');
            for (size_t i = 0; i < v.arr_val.size(); ++i) {
                if (i > 0) out.push_back(',');
                SerializeInto(v.arr_val[i], out);
            }
            out.push_back(']');
            break;
        case JSON_OBJECT: {
            out.push_back('{');
            bool first = true;
            for (std::map<std::string, JsonValue>::const_iterator it = v.obj_val.begin();
                 it != v.obj_val.end(); ++it) {
                if (!first) out.push_back(',');
                first = false;
                out.push_back('"');
                out += JsonEscape(it->first);
                out += "\":";
                SerializeInto(it->second, out);
            }
            out.push_back('}');
            break;
        }
    }
}

} // namespace

bool ParseJson(const std::string& input, JsonValue& out, std::string& err) {
    Parser p(input.data(), input.size());
    if (!p.ParseValue(out, 0)) {
        err = p.err;
        return false;
    }
    p.SkipWs();
    if (p.pos != p.len) {
        err = "Trailing characters after JSON payload";
        return false;
    }
    return true;
}

std::string JsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char hex[8];
                    _snprintf(hex, sizeof(hex), "\\u%04x", (unsigned)c);
                    out += hex;
                } else {
                    out.push_back((char)c);
                }
                break;
        }
    }
    return out;
}

std::string SerializeJson(const JsonValue& val) {
    std::string out;
    out.reserve(256);
    SerializeInto(val, out);
    return out;
}

static const char kB64Table[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string Base64Encode(const unsigned char* data, size_t len) {
    if (!data || len == 0) return std::string();
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        unsigned int n = ((unsigned int)data[i]) << 16;
        if (i + 1 < len) n |= ((unsigned int)data[i + 1]) << 8;
        if (i + 2 < len) n |= ((unsigned int)data[i + 2]);
        out.push_back(kB64Table[(n >> 18) & 63]);
        out.push_back(kB64Table[(n >> 12) & 63]);
        out.push_back((i + 1 < len) ? kB64Table[(n >> 6) & 63] : '=');
        out.push_back((i + 2 < len) ? kB64Table[n & 63] : '=');
    }
    return out;
}

bool Base64Decode(const std::string& encoded, std::vector<unsigned char>& out) {
    out.clear();
    int T[256];
    for (int i = 0; i < 256; ++i) T[i] = -1;
    for (int i = 0; i < 64; ++i) T[(unsigned char)kB64Table[i]] = i;

    unsigned int val = 0;
    int valb = -8;
    for (size_t i = 0; i < encoded.size(); ++i) {
        unsigned char c = (unsigned char)encoded[i];
        if (c == ' ' || c == '\r' || c == '\n' || c == '\t') continue;
        if (c == '=') break;
        if (T[c] == -1) return false;
        val = (val << 6) + (unsigned int)T[c];
        valb += 6;
        if (valb >= 0) {
            out.push_back((unsigned char)((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return true;
}

} // namespace emlab
