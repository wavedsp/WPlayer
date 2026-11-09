/************************************************************************
 *
 *  WPlayer - Minimal JSON
 *
 *  FILE:      json.cpp
 *
 *  PURPOSE:   Strict RFC 8259 parser and STJ-style writer. See json.h.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "json.h"
#include "util.h"

#include <charconv>
#include <cmath>

namespace wplayer::json {

const Value* Value::Find(std::wstring_view name) const
{
  for (auto it = members.rbegin(); it != members.rend(); ++it) {
    if (it->first == name) return &it->second;
  }
  return nullptr;
}

// ===================== Parser =======================

namespace {

class Parser {
public:
  explicit Parser(std::string_view input) : text(input) {}

  Value Document()
  {
    // File.ReadAllText drops a UTF-8 BOM, so accept one here too
    if (text.substr(0, 3) == "\xEF\xBB\xBF") pos = 3;
    Value value = Parse(0);
    SkipSpace();
    if (pos != text.size()) Fail("unexpected data after the document");
    return value;
  }

private:
  [[noreturn]] void Fail(const char* what) const
  {
    throw AppError(L"Settings JSON is invalid at byte " + std::to_wstring(pos) + L": " + Widen(what) + L".",
      AppError::Kind::InvalidData);
  }

  void SkipSpace()
  {
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' || text[pos] == '\n')) ++pos;
  }

  bool Literal(std::string_view word)
  {
    if (text.substr(pos, word.size()) != word) return false;
    pos += word.size();
    return true;
  }

  Value Parse(int depth)
  {
    // STJ's default maximum depth
    if (depth > 64) Fail("nesting is too deep");
    SkipSpace();
    if (pos >= text.size()) Fail("unexpected end of data");
    Value value;
    const char c = text[pos];
    if (c == '{') {
      value.type = Value::Type::Object;
      ++pos;
      SkipSpace();
      if (pos < text.size() && text[pos] == '}') { ++pos; return value; }
      for (;;) {
        SkipSpace();
        if (pos >= text.size() || text[pos] != '"') Fail("expected a property name");
        std::wstring name = StringBody();
        SkipSpace();
        if (pos >= text.size() || text[pos] != ':') Fail("expected ':'");
        ++pos;
        value.members.emplace_back(std::move(name), Parse(depth + 1));
        SkipSpace();
        if (pos < text.size() && text[pos] == ',') { ++pos; continue; }
        if (pos < text.size() && text[pos] == '}') { ++pos; return value; }
        Fail("expected ',' or '}'");
      }
    }
    if (c == '[') {
      value.type = Value::Type::Array;
      ++pos;
      SkipSpace();
      if (pos < text.size() && text[pos] == ']') { ++pos; return value; }
      for (;;) {
        value.items.push_back(Parse(depth + 1));
        SkipSpace();
        if (pos < text.size() && text[pos] == ',') { ++pos; continue; }
        if (pos < text.size() && text[pos] == ']') { ++pos; return value; }
        Fail("expected ',' or ']'");
      }
    }
    if (c == '"') {
      value.type = Value::Type::String;
      value.string = StringBody();
      return value;
    }
    if (Literal("true")) { value.type = Value::Type::Bool; value.boolean = true; return value; }
    if (Literal("false")) { value.type = Value::Type::Bool; return value; }
    if (Literal("null")) return value;
    if (c == '-' || (c >= '0' && c <= '9')) return Number();
    Fail("unexpected character");
  }

  Value Number()
  {
    const size_t start = pos;
    if (text[pos] == '-') ++pos;
    if (pos >= text.size()) Fail("incomplete number");
    if (text[pos] == '0') ++pos;
    else if (text[pos] >= '1' && text[pos] <= '9') { while (pos < text.size() && isdigit(static_cast<unsigned char>(text[pos]))) ++pos; }
    else Fail("invalid number");
    if (pos < text.size() && text[pos] == '.') {
      ++pos;
      if (pos >= text.size() || !isdigit(static_cast<unsigned char>(text[pos]))) Fail("invalid number");
      while (pos < text.size() && isdigit(static_cast<unsigned char>(text[pos]))) ++pos;
    }
    if (pos < text.size() && (text[pos] == 'e' || text[pos] == 'E')) {
      ++pos;
      if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) ++pos;
      if (pos >= text.size() || !isdigit(static_cast<unsigned char>(text[pos]))) Fail("invalid number");
      while (pos < text.size() && isdigit(static_cast<unsigned char>(text[pos]))) ++pos;
    }
    Value value;
    value.type = Value::Type::Number;
    value.numberText = std::string(text.substr(start, pos - start));
    const auto result = std::from_chars(value.numberText.data(), value.numberText.data() + value.numberText.size(), value.number);
    // STJ rejects values that overflow a double rather than reading infinity
    if (result.ec != std::errc() || !std::isfinite(value.number)) Fail("number out of range");
    return value;
  }

  unsigned Hex4()
  {
    if (pos + 4 > text.size()) Fail("incomplete escape");
    unsigned code = 0;
    for (int i = 0; i < 4; ++i) {
      const char h = text[pos++];
      code <<= 4;
      if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
      else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
      else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
      else Fail("invalid escape");
    }
    return code;
  }

  std::wstring StringBody()
  {
    ++pos;
    std::string raw;
    std::wstring result;
    auto flush = [&] { result += Widen(raw); raw.clear(); };
    for (;;) {
      if (pos >= text.size()) Fail("unterminated string");
      const char c = text[pos++];
      if (c == '"') break;
      if (static_cast<unsigned char>(c) < 0x20) Fail("control character in string");
      if (c != '\\') { raw += c; continue; }
      if (pos >= text.size()) Fail("unterminated string");
      const char e = text[pos++];
      flush();
      switch (e) {
      case '"': result += L'"'; break;
      case '\\': result += L'\\'; break;
      case '/': result += L'/'; break;
      case 'b': result += L'\b'; break;
      case 'f': result += L'\f'; break;
      case 'n': result += L'\n'; break;
      case 'r': result += L'\r'; break;
      case 't': result += L'\t'; break;
      case 'u': result += static_cast<wchar_t>(Hex4()); break;
      default: Fail("invalid escape");
      }
    }
    flush();
    return result;
  }

  std::string_view text;
  size_t pos = 0;
};

} // namespace

Value Parse(std::string_view utf8)
{
  return Parser(utf8).Document();
}

// ===================== Writer =======================

/*****************************************************************************
 * Escape
 *
 * JavaScriptEncoder.Default as used by STJ: everything outside printable
 * ASCII, plus the HTML-sensitive characters, becomes \uXXXX with upper-case
 * hex; quote and backslash keep their short forms.
 *
 *****************************************************************************/
std::string Escape(std::wstring_view value)
{
  std::string out = "\"";
  for (wchar_t c : value) {
    switch (c) {
    // STJ's default encoder writes the quote as \u0022
    case L'"': out += "\\u0022"; continue;
    case L'\\': out += "\\\\"; continue;
    case L'\n': out += "\\n"; continue;
    case L'\r': out += "\\r"; continue;
    case L'\t': out += "\\t"; continue;
    case L'\b': out += "\\b"; continue;
    case L'\f': out += "\\f"; continue;
    default: break;
    }
    const bool plain = c >= 0x20 && c < 0x7F && c != L'<' && c != L'>' && c != L'&' && c != L'\'' && c != L'+' && c != L'`';
    if (plain) {
      out += static_cast<char>(c);
    } else {
      char buffer[8];
      snprintf(buffer, sizeof(buffer), "\\u%04X", static_cast<unsigned>(c));
      out += buffer;
    }
  }
  out += '"';
  return out;
}

void Writer::NewLine()
{
  // STJ writes the platform newline; on Windows that is CRLF
  text += "\r\n";
  text.append(counts.size() * 2, ' ');
}

void Writer::BeforeValue()
{
  if (afterName) { afterName = false; return; }
  if (!counts.empty()) {
    if (counts.back() > 0) text += ',';
    NewLine();
    ++counts.back();
  }
}

void Writer::BeginObject() { BeforeValue(); text += '{'; counts.push_back(0); }
void Writer::BeginArray() { BeforeValue(); text += '['; counts.push_back(0); }

void Writer::EndObject()
{
  const int count = counts.back();
  counts.pop_back();
  if (count > 0) NewLine();
  text += '}';
}

void Writer::EndArray()
{
  const int count = counts.back();
  counts.pop_back();
  if (count > 0) NewLine();
  text += ']';
}

void Writer::Name(std::wstring_view name)
{
  BeforeValue();
  text += Escape(name);
  text += ": ";
  afterName = true;
}

void Writer::String(std::wstring_view value) { BeforeValue(); text += Escape(value); }
void Writer::Number(double value) { BeforeValue(); text += Narrow(FormatDouble(value)); }
void Writer::Integer(long long value) { BeforeValue(); text += std::to_string(value); }
void Writer::Bool(bool value) { BeforeValue(); text += value ? "true" : "false"; }
void Writer::Null() { BeforeValue(); text += "null"; }

void Writer::Write(const Value& value)
{
  switch (value.type) {
  case Value::Type::Null: Null(); break;
  case Value::Type::Bool: Bool(value.boolean); break;
  case Value::Type::Number: BeforeValue(); text += value.numberText; break;
  case Value::Type::String: String(value.string); break;
  case Value::Type::Array:
    BeginArray();
    for (const Value& item : value.items) Write(item);
    EndArray();
    break;
  case Value::Type::Object:
    BeginObject();
    for (const auto& [name, member] : value.members) {
      Name(name);
      Write(member);
    }
    EndObject();
    break;
  }
}

} // namespace wplayer::json
