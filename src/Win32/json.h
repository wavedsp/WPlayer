/************************************************************************
 *
 *  WPlayer - Minimal JSON
 *
 *  FILE:      json.h
 *
 *  PURPOSE:   A small JSON document model for settings.json. 1.x wrote
 *             that file with System.Text.Json, so the parser is as strict
 *             as STJ's defaults (no comments, no trailing commas, no
 *             NaN) and the writer reproduces STJ's indented layout and
 *             escaping, so a file written by either version reads the
 *             same in the other.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wplayer::json {

struct Value {
  enum class Type { Null, Bool, Number, String, Array, Object };
  Type type = Type::Null;
  bool boolean = false;
  double number = 0;
  std::string numberText;          // as written, so integers can be checked exactly
  std::wstring string;
  std::vector<Value> items;
  // Insertion order matters for writing; duplicate names keep the last value, as STJ does.
  std::vector<std::pair<std::wstring, Value>> members;

  const Value* Find(std::wstring_view name) const;
};

// Throws AppError(InvalidData) with a position on malformed input.
Value Parse(std::string_view utf8);

// Writes STJ-compatible indented JSON text. Members are emitted in order.
class Writer {
public:
  void BeginObject();
  void EndObject();
  void BeginArray();
  void EndArray();
  void Name(std::wstring_view name);
  void String(std::wstring_view value);
  void Number(double value);
  void Integer(long long value);
  void Bool(bool value);
  void Null();
  // Re-emits a parsed value unchanged, so unknown settings survive a save.
  void Write(const Value& value);
  const std::string& Text() const { return text; }
private:
  void BeforeValue();
  void NewLine();
  std::string text;
  std::vector<int> counts;          // values written in each open container
  bool afterName = false;
};

std::string Escape(std::wstring_view value);

} // namespace wplayer::json
