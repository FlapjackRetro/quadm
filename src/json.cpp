// SPDX-License-Identifier: GPL-3.0-or-later
// A small JSON value (json.h) with a parser and writer. Objects keep their keys in file
// order (logic files and seeds depend on that) with a lazily rebuilt key index.
#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace quadm {

// What a missing key or index returns, so lookups can chain: doc["a"]["b"].
static const Json kNull;

// Rebuilds the key index when the object has changed size since it was built.
bool Json::contains(const std::string &key) const {
    if (type_ != Type::Object) return false;
    if (!index_ || index_->size() != obj_.size()) {
        auto idx = std::make_shared<std::map<std::string, size_t>>();
        for (size_t i = 0; i < obj_.size(); ++i) (*idx)[obj_[i].first] = i;
        const_cast<Json *>(this)->index_ = idx;
    }
    return index_->count(key) != 0;
}

const Json &Json::operator[](const std::string &key) const {
    if (!contains(key)) return kNull;
    return obj_[index_->at(key)].second;
}

// Replaces the value of an existing key in place, else appends; a non-object becomes one.
Json &Json::set(const std::string &key, Json v) {
    if (type_ != Type::Object) { type_ = Type::Object; obj_.clear(); }
    if (contains(key)) {
        Json &slot = obj_[index_->at(key)].second;
        slot = std::move(v);
        return slot;
    }
    obj_.emplace_back(key, std::move(v));
    index_.reset();
    return obj_.back().second;
}

// ---------------------------------------------------------------- writer

static void dump_string(std::string &out, const std::string &s) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else {
                out += static_cast<char>(c);  // UTF-8 passes through
            }
        }
    }
    out += '"';
}

// indent < 0 writes everything on one line.
static void newline(std::string &out, int indent, int depth) {
    if (indent < 0) return;
    out += '\n';
    out.append(static_cast<size_t>(indent * depth), ' ');
}

void Json::dump_to(std::string &out, int indent, int depth) const {
    switch (type_) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += bool_ ? "true" : "false"; break;
    case Type::Number: {
        if (std::isfinite(num_) && num_ == std::floor(num_) && std::fabs(num_) < 1e15) {
            out += std::to_string(static_cast<long long>(num_));
        } else {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.17g", num_);
            out += buf;
        }
        break;
    }
    case Type::String: dump_string(out, str_); break;
    case Type::Array:
        out += '[';
        for (size_t i = 0; i < arr_.size(); ++i) {
            if (i) out += ',';
            newline(out, indent, depth + 1);
            arr_[i].dump_to(out, indent, depth + 1);
        }
        if (!arr_.empty()) newline(out, indent, depth);
        out += ']';
        break;
    case Type::Object:
        out += '{';
        for (size_t i = 0; i < obj_.size(); ++i) {
            if (i) out += ',';
            newline(out, indent, depth + 1);
            dump_string(out, obj_[i].first);
            out += indent < 0 ? ":" : ": ";
            obj_[i].second.dump_to(out, indent, depth + 1);
        }
        if (!obj_.empty()) newline(out, indent, depth);
        out += '}';
        break;
    }
}

std::string Json::dump(int indent) const {
    std::string out;
    dump_to(out, indent, 0);
    return out;
}

// ---------------------------------------------------------------- parser

namespace {

// Recursive descent over the text; throws std::runtime_error with the offset on bad input.
struct Parser {
    const std::string &s;
    size_t i = 0;

    [[noreturn]] void fail(const char *what) const {
        throw std::runtime_error(std::string("JSON: ") + what + " at offset " + std::to_string(i));
    }
    void ws() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i;
    }
    bool lit(const char *word) {
        size_t n = std::char_traits<char>::length(word);
        if (s.compare(i, n, word) == 0) { i += n; return true; }
        return false;
    }
    static void utf8(std::string &out, uint32_t cp) {
        if (cp < 0x80) out += static_cast<char>(cp);
        else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    uint32_t hex4() {
        if (i + 4 > s.size()) fail("short \\u escape");
        uint32_t v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else fail("bad \\u escape");
        }
        return v;
    }
    std::string str() {
        if (s[i] != '"') fail("expected string");
        ++i;
        std::string out;
        while (true) {
            if (i >= s.size()) fail("unterminated string");
            char c = s[i++];
            if (c == '"') break;
            if (c != '\\') { out += c; continue; }
            if (i >= s.size()) fail("bad escape");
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
                uint32_t cp = hex4();
                if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                    i += 2;
                    uint32_t lo = hex4();
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                utf8(out, cp);
                break;
            }
            default: fail("bad escape");
            }
        }
        return out;
    }
    Json value() {
        ws();
        if (i >= s.size()) fail("unexpected end");
        char c = s[i];
        if (c == '{') {
            ++i;
            Json obj = Json::object();
            ws();
            if (i < s.size() && s[i] == '}') { ++i; return obj; }
            while (true) {
                ws();
                std::string key = str();
                ws();
                if (i >= s.size() || s[i] != ':') fail("expected ':'");
                ++i;
                obj.set(key, value());
                ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == '}') { ++i; return obj; }
                fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            ++i;
            Json arr = Json::array();
            ws();
            if (i < s.size() && s[i] == ']') { ++i; return arr; }
            while (true) {
                arr.push_back(value());
                ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == ']') { ++i; return arr; }
                fail("expected ',' or ']'");
            }
        }
        if (c == '"') return Json(str());
        if (lit("true")) return Json(true);
        if (lit("false")) return Json(false);
        if (lit("null")) return Json();
        const char *start = s.c_str() + i;
        char *end = nullptr;
        double d = std::strtod(start, &end);
        if (end == start) fail("unexpected character");
        i += static_cast<size_t>(end - start);
        return Json(d);
    }
};

}  // namespace

Json Json::parse(const std::string &text) {
    Parser p{text};
    Json v = p.value();
    p.ws();
    if (p.i != text.size()) p.fail("trailing characters");
    return v;
}

bool read_json_file(const std::string &path, Json &out, std::string &error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { error = "cannot open " + path; return false; }
    std::stringstream ss;
    ss << f.rdbuf();
    try {
        out = Json::parse(ss.str());
    } catch (const std::exception &e) {
        error = path + ": " + e.what();
        return false;
    }
    return true;
}

// (json.h) Through a .tmp file renamed over the old one, so a crash never leaves half a file.
bool write_json_file(const std::string &path, const Json &value, std::string &error, int indent) {
    std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) { error = "cannot write " + tmp; return false; }
        f << value.dump(indent) << '\n';
        if (!f) { error = "write failed: " + tmp; return false; }
    }
    std::remove(path.c_str());
    if (std::rename(tmp.c_str(), path.c_str()) != 0) { error = "cannot rename " + tmp; return false; }
    return true;
}

}  // namespace quadm
