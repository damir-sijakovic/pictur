// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// A small JSON value, reader and writer: enough for the remote control (src/app/Remote.hpp) and the MCP bridge.

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace pictur::json {

class Value {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };
    using Array = std::vector<Value>;
    using Object = std::map<std::string, Value>;

    Value() = default;
    Value(std::nullptr_t) {}
    Value(bool b) : type_(Type::Bool), bool_(b) {}
    Value(int n) : type_(Type::Number), number_(n) {}
    Value(double n) : type_(Type::Number), number_(n) {}
    Value(const char* s) : type_(Type::String), string_(s) {}
    Value(std::string s) : type_(Type::String), string_(std::move(s)) {}
    Value(Array a) : type_(Type::Array), array_(std::make_shared<Array>(std::move(a))) {}
    Value(Object o) : type_(Type::Object), object_(std::make_shared<Object>(std::move(o))) {}

    Type GetType() const { return type_; }
    bool IsNull() const { return type_ == Type::Null; }
    bool IsNumber() const { return type_ == Type::Number; }
    bool IsString() const { return type_ == Type::String; }
    bool IsArray() const { return type_ == Type::Array; }
    bool IsObject() const { return type_ == Type::Object; }

    bool Bool(bool fallback = false) const { return type_ == Type::Bool ? bool_ : fallback; }
    double Number(double fallback = 0) const { return type_ == Type::Number ? number_ : fallback; }
    const std::string& String() const;
    const Array& Items() const;
    const Object& Members() const;
    // A member of an object (a null value when it is not one, or has none of that name).
    const Value& operator[](const std::string& key) const;
    bool Has(const std::string& key) const { return IsObject() && object_->count(key) > 0; }
    // Sets a member, making the value an object first if it is not one.
    Value& Set(const std::string& key, Value v);
    void Push(Value v); // appends to an array, making the value one first

    std::string Dump() const; // compact, on one line

private:
    Type type_ = Type::Null;
    bool bool_ = false;
    double number_ = 0;
    std::string string_;
    std::shared_ptr<Array> array_;
    std::shared_ptr<Object> object_;
};

// The value in the text, or nothing when it is not valid JSON.
std::optional<Value> Parse(const std::string& text);

} // namespace pictur::json
