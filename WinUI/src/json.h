#pragma once
#include <string>
#include <vector>
#include <utility>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Minimal ordered JSON value (UTF-8). Good enough for config.json / prefs.json.
struct Json {
    enum class T { Null, Bool, Num, Str, Arr, Obj };
    T t = T::Null;
    bool b = false;
    double n = 0;
    bool is_int = false;
    std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;

    Json() = default;
    static Json null() { return Json(); }
    static Json boolean(bool v) { Json j; j.t = T::Bool; j.b = v; return j; }
    static Json num(double v, bool as_int = false) { Json j; j.t = T::Num; j.n = v; j.is_int = as_int; return j; }
    static Json integer(long long v) { return num((double)v, true); }
    static Json str(const std::string& v) { Json j; j.t = T::Str; j.s = v; return j; }
    static Json arr() { Json j; j.t = T::Arr; return j; }
    static Json obj() { Json j; j.t = T::Obj; return j; }

    bool is_null() const { return t == T::Null; }
    bool is_obj() const { return t == T::Obj; }
    bool is_arr() const { return t == T::Arr; }
    bool is_str() const { return t == T::Str; }
    bool is_num() const { return t == T::Num; }
    bool is_bool() const { return t == T::Bool; }

    bool has(const std::string& k) const {
        if (t != T::Obj) return false;
        for (auto& kv : o) if (kv.first == k) return true;
        return false;
    }
    const Json& get(const std::string& k) const {
        static const Json nul;
        if (t != T::Obj) return nul;
        for (auto& kv : o) if (kv.first == k) return kv.second;
        return nul;
    }
    Json& operator[](const std::string& k) {
        if (t != T::Obj) { t = T::Obj; o.clear(); }
        for (auto& kv : o) if (kv.first == k) return kv.second;
        o.emplace_back(k, Json());
        return o.back().second;
    }
    void set(const std::string& k, Json v) { (*this)[k] = std::move(v); }
    void push(Json v) { if (t != T::Arr) { t = T::Arr; a.clear(); } a.push_back(std::move(v)); }

    std::string as_str(const std::string& def = "") const { return t == T::Str ? s : def; }
    double as_num(double def = 0) const {
        if (t == T::Num) return n;
        if (t == T::Bool) return b ? 1 : 0;
        return def;
    }
    long long as_int(long long def = 0) const {
        if (t == T::Num) return is_int ? (long long)n : (long long)std::llround(n);
        if (t == T::Bool) return b ? 1 : 0;
        return def;
    }
    bool as_bool(bool def = false) const {
        if (t == T::Bool) return b;
        if (t == T::Num) return n != 0;
        return def;
    }

    // ---------- parse ----------
    static Json parse(const std::string& text, bool* ok = nullptr) {
        Parser p{ text, 0 };
        Json v;
        p.skip();
        bool good = p.value(v);
        if (good) { p.skip(); good = p.i >= (int)text.size(); }
        if (ok) *ok = good;
        return v;
    }

    // ---------- dump ----------
    static std::string esc(const std::string& in) {
        std::string out = "\"";
        for (unsigned char c : in) {
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                default:
                    if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); out += b; }
                    else out += (char)c;
            }
        }
        out += "\"";
        return out;
    }
    static std::string num_to_str(double v, bool is_int) {
        if (is_int) { char b[32]; snprintf(b, sizeof(b), "%lld", (long long)v); return b; }
        if (std::isnan(v) || std::isinf(v)) return "0.0";
        char b[64];
        snprintf(b, sizeof(b), "%.15g", v);
        if (strtod(b, nullptr) != v) snprintf(b, sizeof(b), "%.17g", v);
        std::string r = b;
        if (r.find('.') == std::string::npos && r.find('e') == std::string::npos && r.find('E') == std::string::npos)
            r += ".0";
        return r;
    }
    void dump_to(std::string& out, int indent, int level) const {
        switch (t) {
        case T::Null: out += "null"; break;
        case T::Bool: out += b ? "true" : "false"; break;
        case T::Num: out += num_to_str(n, is_int); break;
        case T::Str: out += esc(s); break;
        case T::Arr: {
            if (a.empty()) { out += "[]"; break; }
            out += "[";
            for (size_t i = 0; i < a.size(); i++) {
                if (i) out += ",";
                if (indent > 0) { out += "\n"; out.append((level + 1) * indent, ' '); }
                a[i].dump_to(out, indent, level + 1);
            }
            if (indent > 0) { out += "\n"; out.append(level * indent, ' '); }
            out += "]";
            break;
        }
        case T::Obj: {
            if (o.empty()) { out += "{}"; break; }
            out += "{";
            for (size_t i = 0; i < o.size(); i++) {
                if (i) out += ",";
                if (indent > 0) { out += "\n"; out.append((level + 1) * indent, ' '); }
                out += esc(o[i].first);
                out += indent > 0 ? ": " : ":";
                o[i].second.dump_to(out, indent, level + 1);
            }
            if (indent > 0) { out += "\n"; out.append(level * indent, ' '); }
            out += "}";
            break;
        }
        }
    }
    std::string dump(int indent = 2) const {
        std::string out;
        dump_to(out, indent, 0);
        return out;
    }

private:
    struct Parser {
        const std::string& s;
        int i;
        void skip() {
            while (i < (int)s.size()) {
                char c = s[i];
                if (c == ' ' || c == '\t' || c == '\n' || c == '\r') i++;
                else break;
            }
        }
        bool lit(const char* w) {
            int n = (int)strlen(w);
            if (s.compare(i, n, w) == 0) { i += n; return true; }
            return false;
        }
        static void put_utf8(std::string& out, unsigned cp) {
            if (cp < 0x80) out += (char)cp;
            else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
            else if (cp < 0x10000) {
                out += (char)(0xE0 | (cp >> 12));
                out += (char)(0x80 | ((cp >> 6) & 0x3F));
                out += (char)(0x80 | (cp & 0x3F));
            } else {
                out += (char)(0xF0 | (cp >> 18));
                out += (char)(0x80 | ((cp >> 12) & 0x3F));
                out += (char)(0x80 | ((cp >> 6) & 0x3F));
                out += (char)(0x80 | (cp & 0x3F));
            }
        }
        bool hex4(unsigned& v) {
            if (i + 4 > (int)s.size()) return false;
            v = 0;
            for (int k = 0; k < 4; k++) {
                char c = s[i + k];
                v <<= 4;
                if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
                else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
                else return false;
            }
            i += 4;
            return true;
        }
        bool string(std::string& out) {
            if (s[i] != '"') return false;
            i++;
            out.clear();
            while (i < (int)s.size()) {
                unsigned char c = (unsigned char)s[i++];
                if (c == '"') return true;
                if (c == '\\') {
                    if (i >= (int)s.size()) return false;
                    char e = s[i++];
                    switch (e) {
                        case '"': out += '"'; break;
                        case '\\': out += '\\'; break;
                        case '/': out += '/'; break;
                        case 'b': out += '\b'; break;
                        case 'f': out += '\f'; break;
                        case 'n': out += '\n'; break;
                        case 'r': out += '\r'; break;
                        case 't': out += '\t'; break;
                        case 'u': {
                            unsigned cp = 0;
                            if (!hex4(cp)) return false;
                            if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= (int)s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                                i += 2;
                                unsigned lo = 0;
                                if (!hex4(lo)) return false;
                                if (lo >= 0xDC00 && lo <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            }
                            put_utf8(out, cp);
                            break;
                        }
                        default: return false;
                    }
                } else {
                    out += (char)c;
                }
            }
            return false;
        }
        bool value(Json& v) {
            if (i >= (int)s.size()) return false;
            char c = s[i];
            if (c == '{') {
                i++;
                v = Json::obj();
                skip();
                if (i < (int)s.size() && s[i] == '}') { i++; return true; }
                while (true) {
                    skip();
                    std::string k;
                    if (i >= (int)s.size() || !string(k)) return false;
                    skip();
                    if (i >= (int)s.size() || s[i] != ':') return false;
                    i++;
                    skip();
                    Json child;
                    if (!value(child)) return false;
                    v.o.emplace_back(k, std::move(child));
                    skip();
                    if (i >= (int)s.size()) return false;
                    if (s[i] == ',') { i++; continue; }
                    if (s[i] == '}') { i++; return true; }
                    return false;
                }
            }
            if (c == '[') {
                i++;
                v = Json::arr();
                skip();
                if (i < (int)s.size() && s[i] == ']') { i++; return true; }
                while (true) {
                    skip();
                    Json child;
                    if (!value(child)) return false;
                    v.a.push_back(std::move(child));
                    skip();
                    if (i >= (int)s.size()) return false;
                    if (s[i] == ',') { i++; continue; }
                    if (s[i] == ']') { i++; return true; }
                    return false;
                }
            }
            if (c == '"') {
                std::string out;
                if (!string(out)) return false;
                v = Json::str(out);
                return true;
            }
            if (lit("true")) { v = Json::boolean(true); return true; }
            if (lit("false")) { v = Json::boolean(false); return true; }
            if (lit("null")) { v = Json::null(); return true; }
            // number
            int start = i;
            bool is_float = false;
            if (s[i] == '-' || s[i] == '+') i++;
            while (i < (int)s.size() && s[i] >= '0' && s[i] <= '9') i++;
            if (i < (int)s.size() && s[i] == '.') { is_float = true; i++; while (i < (int)s.size() && s[i] >= '0' && s[i] <= '9') i++; }
            if (i < (int)s.size() && (s[i] == 'e' || s[i] == 'E')) {
                is_float = true; i++;
                if (i < (int)s.size() && (s[i] == '-' || s[i] == '+')) i++;
                while (i < (int)s.size() && s[i] >= '0' && s[i] <= '9') i++;
            }
            if (i == start) return false;
            std::string tok = s.substr(start, i - start);
            char* endp = nullptr;
            double d = strtod(tok.c_str(), &endp);
            if (endp == tok.c_str()) return false;
            v = Json::num(d, !is_float);
            return true;
        }
    };
};
