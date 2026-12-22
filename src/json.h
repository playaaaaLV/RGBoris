// Minimal JSON value, parser and serializer (UTF-8).
#pragma once
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace json {

class Value {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };
    using Array = std::vector<Value>;
    using Object = std::vector<std::pair<std::string, Value>>;

    Value() = default;
    Value(std::nullptr_t) {}
    Value(bool b) : type_(Type::Bool), b_(b) {}
    Value(int n) : type_(Type::Number), n_(n) {}
    Value(double n) : type_(Type::Number), n_(n) {}
    Value(float n) : type_(Type::Number), n_(n) {}
    Value(const char* s) : type_(Type::String), s_(s) {}
    Value(std::string s) : type_(Type::String), s_(std::move(s)) {}
    Value(Array a) : type_(Type::Array), a_(std::move(a)) {}
    Value(Object o) : type_(Type::Object), o_(std::move(o)) {}

    static Value MakeArray() { return Value(Array{}); }
    static Value MakeObject() { return Value(Object{}); }

    Type type() const { return type_; }
    bool IsNull() const { return type_ == Type::Null; }
    bool IsBool() const { return type_ == Type::Bool; }
    bool IsNumber() const { return type_ == Type::Number; }
    bool IsString() const { return type_ == Type::String; }
    bool IsArray() const { return type_ == Type::Array; }
    bool IsObject() const { return type_ == Type::Object; }

    bool AsBool(bool def = false) const { return type_ == Type::Bool ? b_ : def; }
    double AsNumber(double def = 0) const { return type_ == Type::Number ? n_ : def; }
    int AsInt(int def = 0) const { return type_ == Type::Number ? (int)std::lround(n_) : def; }
    const std::string& AsString() const { static const std::string e; return type_ == Type::String ? s_ : e; }
    std::string AsString(const std::string& def) const { return type_ == Type::String ? s_ : def; }

    const Array& AsArray() const { static const Array e; return type_ == Type::Array ? a_ : e; }
    Array& MutArray() { if (type_ != Type::Array) { *this = MakeArray(); } return a_; }
    const Object& AsObject() const { static const Object e; return type_ == Type::Object ? o_ : e; }
    Object& MutObject() { if (type_ != Type::Object) { *this = MakeObject(); } return o_; }

    const Value& operator[](const std::string& key) const {
        static const Value nullValue;
        if (type_ != Type::Object) return nullValue;
        for (auto& kv : o_) if (kv.first == key) return kv.second;
        return nullValue;
    }
    Value& operator[](const std::string& key) {
        auto& obj = MutObject();
        for (auto& kv : obj) if (kv.first == key) return kv.second;
        obj.emplace_back(key, Value());
        return obj.back().second;
    }
    bool Has(const std::string& key) const {
        if (type_ != Type::Object) return false;
        for (auto& kv : o_) if (kv.first == key) return true;
        return false;
    }
    void Push(Value v) { MutArray().push_back(std::move(v)); }

private:
    Type type_ = Type::Null;
    bool b_ = false;
    double n_ = 0;
    std::string s_;
    Array a_;
    Object o_;
};

namespace detail {

struct Parser {
    const std::string& s;
    size_t i = 0;
    bool ok = true;

    void Ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i; }
    bool Eat(char c) { Ws(); if (i < s.size() && s[i] == c) { ++i; return true; } return false; }
    bool Lit(const char* l) {
        size_t n = strlen(l);
        if (s.compare(i, n, l) == 0) { i += n; return true; }
        return false;
    }
    static void AppendUtf8(std::string& out, uint32_t cp) {
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
        else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
    }
    bool Hex4(uint32_t& v) {
        if (i + 4 > s.size()) return false;
        v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return false;
        }
        return true;
    }
    std::string Str() {
        std::string out;
        ++i;  // opening quote
        while (i < s.size()) {
            char c = s[i++];
            if (c == '"') return out;
            if (c != '\\') { out += c; continue; }
            if (i >= s.size()) break;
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
                uint32_t cp;
                if (!Hex4(cp)) { ok = false; return out; }
                if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                    i += 2;
                    uint32_t lo;
                    if (!Hex4(lo)) { ok = false; return out; }
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                AppendUtf8(out, cp);
                break;
            }
            default: ok = false; return out;
            }
        }
        ok = false;
        return out;
    }
    Value Val(int depth) {
        if (depth > 64) { ok = false; return {}; }
        Ws();
        if (i >= s.size()) { ok = false; return {}; }
        char c = s[i];
        if (c == '{') {
            ++i;
            Value v = Value::MakeObject();
            if (Eat('}')) return v;
            do {
                Ws();
                if (i >= s.size() || s[i] != '"') { ok = false; return v; }
                std::string k = Str();
                if (!Eat(':')) { ok = false; return v; }
                Value child = Val(depth + 1);
                if (!ok) return v;
                v.MutObject().emplace_back(std::move(k), std::move(child));
            } while (Eat(','));
            if (!Eat('}')) ok = false;
            return v;
        }
        if (c == '[') {
            ++i;
            Value v = Value::MakeArray();
            if (Eat(']')) return v;
            do {
                Value child = Val(depth + 1);
                if (!ok) return v;
                v.MutArray().push_back(std::move(child));
            } while (Eat(','));
            if (!Eat(']')) ok = false;
            return v;
        }
        if (c == '"') return Value(Str());
        if (Lit("true")) return Value(true);
        if (Lit("false")) return Value(false);
        if (Lit("null")) return Value();
        size_t start = i;
        while (i < s.size() && (isdigit((unsigned char)s[i]) || s[i] == '-' || s[i] == '+' || s[i] == '.' || s[i] == 'e' || s[i] == 'E')) ++i;
        if (start == i) { ok = false; return {}; }
        return Value(strtod(s.c_str() + start, nullptr));
    }
};

inline void DumpString(std::string& out, const std::string& str) {
    out += '"';
    for (unsigned char c : str) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) { char buf[8]; snprintf(buf, sizeof buf, "\\u%04x", c); out += buf; }
            else out += (char)c;
        }
    }
    out += '"';
}

inline void Dump(std::string& out, const Value& v, bool pretty, int indent) {
    auto nl = [&](int ind) { if (pretty) { out += '\n'; out.append(ind * 2, ' '); } };
    switch (v.type()) {
    case Value::Type::Null: out += "null"; break;
    case Value::Type::Bool: out += v.AsBool() ? "true" : "false"; break;
    case Value::Type::Number: {
        double n = v.AsNumber();
        char buf[32];
        if (std::isfinite(n) && n == std::floor(n) && std::fabs(n) < 1e15) snprintf(buf, sizeof buf, "%lld", (long long)n);
        else snprintf(buf, sizeof buf, "%.6g", std::isfinite(n) ? n : 0.0);
        out += buf;
        break;
    }
    case Value::Type::String: DumpString(out, v.AsString()); break;
    case Value::Type::Array: {
        const auto& a = v.AsArray();
        out += '[';
        bool scalars = true;
        for (auto& e : a) if (e.IsArray() || e.IsObject()) scalars = false;
        for (size_t k = 0; k < a.size(); ++k) {
            if (k) out += pretty && scalars ? ", " : ",";
            if (!scalars) nl(indent + 1);
            Dump(out, a[k], pretty, indent + 1);
        }
        if (!scalars && !a.empty()) nl(indent);
        out += ']';
        break;
    }
    case Value::Type::Object: {
        const auto& o = v.AsObject();
        out += '{';
        for (size_t k = 0; k < o.size(); ++k) {
            if (k) out += ',';
            nl(indent + 1);
            DumpString(out, o[k].first);
            out += pretty ? ": " : ":";
            Dump(out, o[k].second, pretty, indent + 1);
        }
        if (!o.empty()) nl(indent);
        out += '}';
        break;
    }
    }
}

}  // namespace detail

inline Value Parse(const std::string& text, bool* ok = nullptr) {
    detail::Parser p{text};
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) p.i = 3;
    Value v = p.Val(0);
    p.Ws();
    if (p.i != text.size()) p.ok = false;
    if (ok) *ok = p.ok;
    return p.ok ? v : Value();
}

inline std::string Dump(const Value& v, bool pretty = false) {
    std::string out;
    detail::Dump(out, v, pretty, 0);
    return out;
}

}  // namespace json
