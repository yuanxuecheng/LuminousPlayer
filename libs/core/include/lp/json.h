#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace lp {

// 轻量 JSON 值（无第三方依赖）。解析失败时 parse() 返回 false 并填充 error。
class Json {
public:
  enum class Type : uint8_t { Null, Bool, Number, String, Array, Object };

  Json() = default;
  static Json makeNull() { return Json(); }
  static Json makeBool(bool v) { Json j; j.type_ = Type::Bool; j.bool_ = v; return j; }
  static Json makeNumber(double v) { Json j; j.type_ = Type::Number; j.num_ = v; return j; }
  static Json makeString(std::string v) { Json j; j.type_ = Type::String; j.str_ = std::move(v); return j; }
  static Json makeArray() { Json j; j.type_ = Type::Array; return j; }
  static Json makeObject() { Json j; j.type_ = Type::Object; return j; }

  Type type() const noexcept { return type_; }
  bool isNull() const noexcept { return type_ == Type::Null; }
  bool isBool() const noexcept { return type_ == Type::Bool; }
  bool isNumber() const noexcept { return type_ == Type::Number; }
  bool isString() const noexcept { return type_ == Type::String; }
  bool isArray() const noexcept { return type_ == Type::Array; }
  bool isObject() const noexcept { return type_ == Type::Object; }

  bool asBool(bool def = false) const noexcept { return type_ == Type::Bool ? bool_ : def; }
  double asNumber(double def = 0.0) const noexcept { return type_ == Type::Number ? num_ : def; }
  int64_t asInt(int64_t def = 0) const noexcept {
    return type_ == Type::Number ? static_cast<int64_t>(num_) : def;
  }
  const std::string& asString() const noexcept { return str_; }
  std::string asStringOr(const std::string& def) const { return type_ == Type::String ? str_ : def; }

  // 数组访问
  void push(Json v) { type_ = Type::Array; arr_.push_back(std::move(v)); }
  size_t size() const noexcept { return type_ == Type::Array ? arr_.size() : (type_ == Type::Object ? obj_.size() : 0); }
  const Json& at(size_t i) const noexcept;

  // 对象访问：find 返回 nullptr 表示不存在
  const Json* find(const std::string& key) const noexcept;
  Json& operator[](const std::string& key) {
    type_ = Type::Object;
    return obj_[key];
  }
  const std::map<std::string, Json>& members() const noexcept { return obj_; }
  const std::vector<Json>& items() const noexcept { return arr_; }

  // 便捷取值：路径不存在/类型不符返回默认值
  std::string getString(const std::string& key, const std::string& def = {}) const;
  double getNumber(const std::string& key, double def = 0.0) const;
  int64_t getInt(const std::string& key, int64_t def = 0) const;

  static bool parse(const std::string& text, Json& out, std::string* error = nullptr);
  std::string dump(int indent = -1) const;

private:
  void dumpTo(std::string& out, int indent, int depth) const;

  Type type_ = Type::Null;
  bool bool_ = false;
  double num_ = 0.0;
  std::string str_;
  std::vector<Json> arr_;
  std::map<std::string, Json> obj_;
};

} // namespace lp