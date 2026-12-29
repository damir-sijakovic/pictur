// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#include "app/Json.hpp"

#include <cmath>
#include <cstdlib>
#include <format>

namespace pictur::json {

namespace {

const Value kNull;
const std::string kEmptyString;
const Value::Array kEmptyArray;
const Value::Object kEmptyObject;

void DumpString(const std::string& s, std::string& out)
{
    out += '"';
    for (char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20)
                out += std::format("\\u{:04x}", int(c));
            else
                out += c;
        }
    }
    out += '"';
}

void DumpValue(const Value& v, std::string& out)
{
    switch (v.GetType()) {
    case Value::Type::Null: out += "null"; break;
    case Value::Type::Bool: out += v.Bool() ? "true" : "false"; break;
    case Value::Type::Number: {
        const double n = v.Number();
        if (!std::isfinite(n))
            out += "null";
        else if (n == std::floor(n) && std::abs(n) < 1e15)
            out += std::format("{}", static_cast<long long>(n));
        else
            out += std::format("{}", n);
        break;
    }
    case Value::Type::String: DumpString(v.String(), out); break;
    case Value::Type::Array: {
        out += '[';
        bool first = true;
        for (const Value& item : v.Items()) {
            if (!first)
                out += ',';
            first = false;
            DumpValue(item, out);
        }
        out += ']';
        break;
    }
    case Value::Type::Object: {
        out += '{';
        bool first = true;
        for (const auto& [key, item] : v.Members()) {
            if (!first)
                out += ',';
            first = false;
            DumpString(key, out);
            out += ':';
            DumpValue(item, out);
        }
        out += '}';
        break;
    }
    }
}

class Reader {
public:
    explicit Reader(const std::string& text) : s_(text) {}

    std::optional<Value> Document()
    {
        auto v = ReadValue(0);
        Space();
        if (!v || pos_ != s_.size())
            return std::nullopt;
        return v;
    }

private:
    void Space()
    {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r'))
            ++pos_;
    }

    bool Literal(const char* word)
    {
        const std::string w(word);
        if (s_.compare(pos_, w.size(), w) != 0)
            return false;
        pos_ += w.size();
        return true;
    }

    std::optional<Value> ReadValue(int depth)
    {
        if (depth > 64)
            return std::nullopt;
        Space();
        if (pos_ >= s_.size())
            return std::nullopt;
        const char c = s_[pos_];
        if (c == '{') {
            ++pos_;
            Value::Object members;
            Space();
            if (pos_ < s_.size() && s_[pos_] == '}') {
                ++pos_;
                return Value(std::move(members));
            }
            while (true) {
                Space();
                auto key = ReadString();
                Space();
                if (!key || pos_ >= s_.size() || s_[pos_++] != ':')
                    return std::nullopt;
                auto item = ReadValue(depth + 1);
                if (!item)
                    return std::nullopt;
                members[*key] = std::move(*item);
                Space();
                if (pos_ >= s_.size())
                    return std::nullopt;
                if (s_[pos_] == ',') {
                    ++pos_;
                    continue;
                }
                if (s_[pos_++] != '}')
                    return std::nullopt;
                return Value(std::move(members));
            }
        }
        if (c == '[') {
            ++pos_;
            Value::Array items;
            Space();
            if (pos_ < s_.size() && s_[pos_] == ']') {
                ++pos_;
                return Value(std::move(items));
            }
            while (true) {
                auto item = ReadValue(depth + 1);
                if (!item)
                    return std::nullopt;
                items.push_back(std::move(*item));
                Space();
                if (pos_ >= s_.size())
                    return std::nullopt;
                if (s_[pos_] == ',') {
                    ++pos_;
                    continue;
                }
                if (s_[pos_++] != ']')
                    return std::nullopt;
                return Value(std::move(items));
            }
        }
        if (c == '"') {
            auto str = ReadString();
            return str ? std::optional<Value>(Value(std::move(*str))) : std::nullopt;
        }
        if (Literal("true"))
            return Value(true);
        if (Literal("false"))
            return Value(false);
        if (Literal("null"))
            return Value();
        // A number.
        const char* begin = s_.c_str() + pos_;
        char* end = nullptr;
        const double n = std::strtod(begin, &end);
        if (end == begin)
            return std::nullopt;
        pos_ += size_t(end - begin);
        return Value(n);
    }

    static void AppendUtf8(std::string& out, unsigned cp)
    {
        if (cp < 0x80) {
            out += char(cp);
        } else if (cp < 0x800) {
            out += char(0xC0 | (cp >> 6));
            out += char(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += char(0xE0 | (cp >> 12));
            out += char(0x80 | ((cp >> 6) & 0x3F));
            out += char(0x80 | (cp & 0x3F));
        } else {
            out += char(0xF0 | (cp >> 18));
            out += char(0x80 | ((cp >> 12) & 0x3F));
            out += char(0x80 | ((cp >> 6) & 0x3F));
            out += char(0x80 | (cp & 0x3F));
        }
    }

    std::optional<unsigned> Hex4()
    {
        if (pos_ + 4 > s_.size())
            return std::nullopt;
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            const char h = s_[pos_++];
            v <<= 4;
            if (h >= '0' && h <= '9')
                v |= unsigned(h - '0');
            else if (h >= 'a' && h <= 'f')
                v |= unsigned(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F')
                v |= unsigned(h - 'A' + 10);
            else
                return std::nullopt;
        }
        return v;
    }

    std::optional<std::string> ReadString()
    {
        if (pos_ >= s_.size() || s_[pos_] != '"')
            return std::nullopt;
        ++pos_;
        std::string out;
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"')
                return out;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (pos_ >= s_.size())
                return std::nullopt;
            switch (const char e = s_[pos_++]) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                auto cp = Hex4();
                if (!cp)
                    return std::nullopt;
                // A surrogate pair: the second half follows as another \u.
                if (*cp >= 0xD800 && *cp < 0xDC00 && s_.compare(pos_, 2, "\\u") == 0) {
                    pos_ += 2;
                    auto low = Hex4();
                    if (!low)
                        return std::nullopt;
                    *cp = 0x10000 + ((*cp - 0xD800) << 10) + (*low - 0xDC00);
                }
                AppendUtf8(out, *cp);
                break;
            }
            default:
                (void)e;
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    const std::string& s_;
    size_t pos_ = 0;
};

} // namespace

const std::string& Value::String() const
{
    return type_ == Type::String ? string_ : kEmptyString;
}

const Value::Array& Value::Items() const
{
    return type_ == Type::Array ? *array_ : kEmptyArray;
}

const Value::Object& Value::Members() const
{
    return type_ == Type::Object ? *object_ : kEmptyObject;
}

const Value& Value::operator[](const std::string& key) const
{
    if (type_ != Type::Object)
        return kNull;
    const auto it = object_->find(key);
    return it != object_->end() ? it->second : kNull;
}

Value& Value::Set(const std::string& key, Value v)
{
    if (type_ != Type::Object) {
        *this = Value(Object{});
    } else if (object_.use_count() > 1) {
        object_ = std::make_shared<Object>(*object_);
    }
    (*object_)[key] = std::move(v);
    return *this;
}

void Value::Push(Value v)
{
    if (type_ != Type::Array) {
        *this = Value(Array{});
    } else if (array_.use_count() > 1) {
        array_ = std::make_shared<Array>(*array_);
    }
    array_->push_back(std::move(v));
}

std::string Value::Dump() const
{
    std::string out;
    DumpValue(*this, out);
    return out;
}

std::optional<Value> Parse(const std::string& text)
{
    return Reader(text).Document();
}

} // namespace pictur::json
