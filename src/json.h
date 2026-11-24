// Small JSON value: parse and write (templates in the database, settings, session and animation files).
#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>

struct Json {
  enum Kind { Null, Bool, Num, Str, Arr, Obj } kind = Null;
  bool b = false; double n = 0; std::string s;
  std::vector<Json> a; std::map<std::string, Json> o;
  Json() = default;
  Json(double v) : kind(Num), n(v) {}
  Json(int v) : kind(Num), n(v) {}
  Json(bool v) : kind(Bool), b(v) {}
  Json(const char* v) : kind(Str), s(v) {}
  Json(std::string v) : kind(Str), s(std::move(v)) {}
  static Json array() { Json j; j.kind = Arr; return j; }
  static Json object() { Json j; j.kind = Obj; return j; }
  bool isNull() const { return kind == Null; }
  const Json& operator[](size_t i) const { static Json none; return kind == Arr && i < a.size() ? a[i] : none; }
  const Json& operator[](const std::string& k) const { static Json none; if (kind != Obj) return none; auto it = o.find(k); return it == o.end() ? none : it->second; }
  Json& set(const std::string& k, Json v) { kind = Obj; return o[k] = std::move(v); }
  Json& push(Json v) { kind = Arr; a.push_back(std::move(v)); return a.back(); }
  size_t size() const { return kind == Arr ? a.size() : kind == Obj ? o.size() : 0; }
  double num(double def = 0) const { return kind == Num ? n : kind == Bool ? (b ? 1 : 0) : def; }
  std::string str(const std::string& def = "") const { return kind == Str ? s : def; }
  bool boolean(bool def = false) const { return kind == Bool ? b : kind == Num ? n != 0 : def; }
  bool has(const std::string& k) const { return kind == Obj && o.count(k); }
};
Json parseJson(const std::string& text, std::string* err = nullptr);
std::string toJson(const Json& j, bool pretty = false);
