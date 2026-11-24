// SPDX-License-Identifier: GPL-3.0-or-later
// Minimal JSON for QuadM's own data files (logic files, seed files). Objects keep key order.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace quadm {

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool b) : type_(Type::Bool), bool_(b) {}
    Json(double n) : type_(Type::Number), num_(n) {}
    Json(int n) : type_(Type::Number), num_(n) {}
    Json(int64_t n) : type_(Type::Number), num_(static_cast<double>(n)) {}
    Json(const char *s) : type_(Type::String), str_(s) {}
    Json(std::string s) : type_(Type::String), str_(std::move(s)) {}

    static Json array() { Json j; j.type_ = Type::Array; return j; }
    static Json object() { Json j; j.type_ = Type::Object; return j; }

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::Null; }
    bool is_bool() const { return type_ == Type::Bool; }
    bool is_number() const { return type_ == Type::Number; }
    bool is_string() const { return type_ == Type::String; }
    bool is_array() const { return type_ == Type::Array; }
    bool is_object() const { return type_ == Type::Object; }

    bool as_bool() const { return bool_; }
    double as_number() const { return num_; }
    int as_int() const { return static_cast<int>(num_); }
    const std::string &as_string() const { return str_; }

    // Arrays
    size_t size() const { return type_ == Type::Array ? arr_.size() : obj_.size(); }
    const Json &operator[](size_t i) const { return arr_[i]; }
    const std::vector<Json> &items() const { return arr_; }
    void push_back(Json v) { arr_.push_back(std::move(v)); }

    // Objects (insertion order kept)
    bool contains(const std::string &key) const;
    const Json &operator[](const std::string &key) const;  // null Json if missing
    Json &set(const std::string &key, Json v);              // insert or replace
    const std::vector<std::pair<std::string, Json>> &members() const { return obj_; }

    std::string dump(int indent = -1) const;

    // Throws std::runtime_error with a position on malformed input.
    static Json parse(const std::string &text);

private:
    void dump_to(std::string &out, int indent, int depth) const;

    Type type_ = Type::Null;
    bool bool_ = false;
    double num_ = 0;
    std::string str_;
    std::vector<Json> arr_;
    std::vector<std::pair<std::string, Json>> obj_;
    std::shared_ptr<std::map<std::string, size_t>> index_;  // key -> position, built lazily
};

bool read_json_file(const std::string &path, Json &out, std::string &error);
bool write_json_file(const std::string &path, const Json &value, std::string &error, int indent = 1);

}  // namespace quadm
