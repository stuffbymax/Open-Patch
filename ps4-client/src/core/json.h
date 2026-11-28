// Minimal JSON value + strict parser. Treats input as untrusted: depth and size limited.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace op {

class Json {
public:
    enum Type { Null, Bool, Number, String, Array, Object };

    Json() = default;
    static Json MakeObject() { Json j; j.type_ = Object; return j; }
    static Json MakeArray() { Json j; j.type_ = Array; return j; }
    static Json MakeString(std::string s) { Json j; j.type_ = String; j.str_ = std::move(s); return j; }
    static Json MakeInt(int64_t v) { Json j; j.type_ = Number; j.int_ = v; j.num_ = (double)v; j.isInt_ = true; return j; }
    static Json MakeDouble(double v) { Json j; j.type_ = Number; j.num_ = v; return j; }
    static Json MakeBool(bool b) { Json j; j.type_ = Bool; j.bool_ = b; return j; }

    // Returns false and fills err on malformed input. maxDepth guards against stack exhaustion.
    static bool Parse(const std::string& text, Json& out, std::string& err, int maxDepth = 24);

    Type type() const { return type_; }
    bool IsObject() const { return type_ == Object; }
    bool IsArray() const { return type_ == Array; }
    bool IsString() const { return type_ == String; }
    bool IsNumber() const { return type_ == Number; }
    bool IsNull() const { return type_ == Null; }

    // Safe accessors: wrong type yields the default, never a crash.
    std::string Str(const std::string& def = "") const { return type_ == String ? str_ : def; }
    int64_t Int(int64_t def = 0) const { return type_ == Number ? (isInt_ ? int_ : (int64_t)num_) : def; }
    double Num(double def = 0) const { return type_ == Number ? num_ : def; }
    bool AsBool(bool def = false) const { return type_ == Bool ? bool_ : def; }

    size_t Size() const { return type_ == Array ? arr_.size() : type_ == Object ? obj_.size() : 0; }
    const Json& At(size_t i) const;
    const Json& operator[](const std::string& key) const;   // missing key -> shared null
    bool Has(const std::string& key) const;
    const std::vector<Json>& Items() const { return arr_; }
    const std::vector<std::pair<std::string, Json>>& Members() const { return obj_; }

    Json& Set(const std::string& key, Json v);
    Json& Push(Json v);

    std::string Dump(bool pretty = false) const;

private:
    void DumpTo(std::string& out, bool pretty, int level) const;
    Type type_ = Null;
    bool bool_ = false, isInt_ = false;
    int64_t int_ = 0;
    double num_ = 0;
    std::string str_;
    std::vector<Json> arr_;
    std::vector<std::pair<std::string, Json>> obj_;
};

}  // namespace op
