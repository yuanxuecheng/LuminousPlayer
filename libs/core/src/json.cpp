#include "lp/json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace lp {
namespace {

const Json kNull;

struct Parser {
  const std::string& s;
  size_t i = 0;
  std::string err;

  explicit Parser(const std::string& text) : s(text) {}

  void skipWs() {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
  }
  bool fail(const char* msg) {
    if (err.empty()) err = std::string(msg) + " at offset " + std::to_string(i);
    return false;
  }
  bool parseValue(Json& out, int depth) {
    if (depth > 64) return fail("nesting too deep");
    skipWs();
    if (i >= s.size()) return fail("unexpected end");
    const char c = s[i];
    if (c == '{') return parseObject(out, depth);
    if (c == '[') return parseArray(out, depth);
    if (c == '"') {
      std::string str;
      if (!parseString(str)) return false;
      out = Json::makeString(std::move(str));
      return true;
    }
    if (c == 't' && s.compare(i, 4, "true") == 0) { i += 4; out = Json::makeBool(true); return true; }
    if (c == 'f' && s.compare(i, 5, "false") == 0) { i += 5; out = Json::makeBool(false); return true; }
    if (c == 'n' && s.compare(i, 4, "null") == 0) { i += 4; out = Json(); return true; }
    return parseNumber(out);
  }
  bool parseNumber(Json& out) {
    const size_t start = i;
    if (i < s.size() && (s[i] == '-' || s[i] == '+')) ++i;
    bool any = false;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') { ++i; any = true; }
    if (i < s.size() && s[i] == '.') {
      ++i;
      while (i < s.size() && s[i] >= '0' && s[i] <= '9') { ++i; any = true; }
    }
    if (!any) return fail("invalid token");
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
      ++i;
      if (i < s.size() && (s[i] == '-' || s[i] == '+')) ++i;
      bool expAny = false;
      while (i < s.size() && s[i] >= '0' && s[i] <= '9') { ++i; expAny = true; }
      if (!expAny) return fail("invalid exponent");
    }
    out = Json::makeNumber(std::strtod(s.substr(start, i - start).c_str(), nullptr));
    return true;
  }
  static void appendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
      out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  }
  bool parseHex4(uint32_t& v) {
    if (i + 4 > s.size()) return fail("bad unicode escape");
    v = 0;
    for (int k = 0; k < 4; ++k) {
      const char h = s[i++];
      v <<= 4;
      if (h >= '0' && h <= '9') v |= static_cast<uint32_t>(h - '0');
      else if (h >= 'a' && h <= 'f') v |= static_cast<uint32_t>(h - 'a' + 10);
      else if (h >= 'A' && h <= 'F') v |= static_cast<uint32_t>(h - 'A' + 10);
      else return fail("bad hex digit");
    }
    return true;
  }
  bool parseString(std::string& out) {
    if (s[i] != '"') return fail("expected string");
    ++i;
    out.clear();
    while (i < s.size()) {
      const char c = s[i++];
      if (c == '"') return true;
      if (c != '\\') { out.push_back(c); continue; }
      if (i >= s.size()) return fail("bad escape");
      const char e = s[i++];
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
          uint32_t cp = 0;
          if (!parseHex4(cp)) return false;
          if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
            const size_t save = i;
            i += 2;
            uint32_t lo = 0;
            if (parseHex4(lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
              cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            } else {
              i = save;
            }
          }
          appendUtf8(out, cp);
          break;
        }
        default: return fail("unknown escape");
      }
    }
    return fail("unterminated string");
  }
  bool parseArray(Json& out, int depth) {
    ++i; // [
    out = Json::makeArray();
    skipWs();
    if (i < s.size() && s[i] == ']') { ++i; return true; }
    while (true) {
      Json v;
      if (!parseValue(v, depth + 1)) return false;
      out.push(std::move(v));
      skipWs();
      if (i >= s.size()) return fail("unterminated array");
      if (s[i] == ',') { ++i; continue; }
      if (s[i] == ']') { ++i; return true; }
      return fail("expected ',' or ']'");
    }
  }
  bool parseObject(Json& out, int depth) {
    ++i; // {
    out = Json::makeObject();
    skipWs();
    if (i < s.size() && s[i] == '}') { ++i; return true; }
    while (true) {
      skipWs();
      if (i >= s.size() || s[i] != '"') return fail("expected key");
      std::string key;
      if (!parseString(key)) return false;
      skipWs();
      if (i >= s.size() || s[i] != ':') return fail("expected ':'");
      ++i;
      Json v;
      if (!parseValue(v, depth + 1)) return false;
      out[std::move(key)] = std::move(v);
      skipWs();
      if (i >= s.size()) return fail("unterminated object");
      if (s[i] == ',') { ++i; continue; }
      if (s[i] == '}') { ++i; return true; }
      return fail("expected ',' or '}'");
    }
  }
};

void escapeTo(std::string& out, const std::string& s) {
  out.push_back('"');
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof buf, "\\u%04x", c);
          out += buf;
        } else {
          out.push_back(static_cast<char>(c));
        }
    }
  }
  out.push_back('"');
}

} // namespace

const Json& Json::at(size_t i) const noexcept {
  if (type_ != Type::Array || i >= arr_.size()) return kNull;
  return arr_[i];
}

const Json* Json::find(const std::string& key) const noexcept {
  if (type_ != Type::Object) return nullptr;
  const auto it = obj_.find(key);
  return it == obj_.end() ? nullptr : &it->second;
}

std::string Json::getString(const std::string& key, const std::string& def) const {
  const Json* v = find(key);
  return v && v->isString() ? v->str_ : def;
}
double Json::getNumber(const std::string& key, double def) const {
  const Json* v = find(key);
  if (!v) return def;
  if (v->isNumber()) return v->num_;
  // ffprobe 常把数字输出为字符串（"123.456000" / "48000"）
  if (v->isString() && !v->str_.empty()) {
    char* end = nullptr;
    const double r = std::strtod(v->str_.c_str(), &end);
    if (end != v->str_.c_str()) return r;
  }
  return def;
}
int64_t Json::getInt(const std::string& key, int64_t def) const {
  const Json* v = find(key);
  if (!v) return def;
  if (v->isNumber()) return static_cast<int64_t>(v->num_);
  if (v->isString()) {
    char* end = nullptr;
    const long long r = std::strtoll(v->str_.c_str(), &end, 10);
    return end != v->str_.c_str() ? static_cast<int64_t>(r) : def;
  }
  return def;
}

bool Json::parse(const std::string& text, Json& out, std::string* error) {
  Parser p(text);
  // 跳过 UTF-8 BOM
  if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
      static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
    p.i = 3;
  Json v;
  if (!p.parseValue(v, 0)) {
    if (error) *error = p.err;
    return false;
  }
  p.skipWs();
  if (p.i != text.size()) {
    if (error) *error = "trailing characters at offset " + std::to_string(p.i);
    return false;
  }
  out = std::move(v);
  return true;
}

void Json::dumpTo(std::string& out, int indent, int depth) const {
  auto newline = [&](int d) {
    if (indent < 0) return;
    out.push_back('\n');
    out.append(static_cast<size_t>(indent * d), ' ');
  };
  switch (type_) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += bool_ ? "true" : "false"; break;
    case Type::Number: {
      char buf[64];
      if (std::isfinite(num_) && std::floor(num_) == num_ && std::fabs(num_) < 9e15)
        std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(num_));
      else
        std::snprintf(buf, sizeof buf, "%.10g", num_);
      out += buf;
      break;
    }
    case Type::String: escapeTo(out, str_); break;
    case Type::Array: {
      if (arr_.empty()) { out += "[]"; break; }
      out.push_back('[');
      for (size_t i = 0; i < arr_.size(); ++i) {
        if (i) out.push_back(',');
        newline(depth + 1);
        arr_[i].dumpTo(out, indent, depth + 1);
      }
      newline(depth);
      out.push_back(']');
      break;
    }
    case Type::Object: {
      if (obj_.empty()) { out += "{}"; break; }
      out.push_back('{');
      bool first = true;
      for (const auto& kv : obj_) {
        if (!first) out.push_back(',');
        first = false;
        newline(depth + 1);
        escapeTo(out, kv.first);
        out.push_back(':');
        if (indent >= 0) out.push_back(' ');
        kv.second.dumpTo(out, indent, depth + 1);
      }
      newline(depth);
      out.push_back('}');
      break;
    }
  }
}

std::string Json::dump(int indent) const {
  std::string out;
  dumpTo(out, indent, 0);
  return out;
}

} // namespace lp