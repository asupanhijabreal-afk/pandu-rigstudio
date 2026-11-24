// helpers, i18n and JSON
#include "core.h"
#include "i18n.h"
#include "json.h"
#include <cstdarg>
#include <cstdio>
#include <unordered_map>
#include "platform.h"

M4 invert(const M4& m) {
  M4 inv;
  inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
  inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
  inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
  inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
  inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
  inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
  inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
  inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
  inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
  inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
  inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
  inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
  inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
  inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
  inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
  inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
  float det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
  if (std::fabs(det) < 1e-20f) return ident();
  for (float& v : inv) v /= det;
  return inv;
}

std::string lower(std::string s) { for (char& c : s) c = (char)std::tolower((unsigned char)c); return s; }
std::string strf(const char* fmt, ...) {
  char buf[2048]; va_list ap; va_start(ap, fmt); int n = std::vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
  if (n < (int)sizeof buf) return std::string(buf, n > 0 ? n : 0);
  std::string s(n + 1, '\0'); va_start(ap, fmt); std::vsnprintf(s.data(), s.size(), fmt, ap); va_end(ap); s.resize(n); return s;
}
std::string fmtNum(double v) {
  long long n = (long long)std::llround(v); bool neg = n < 0; if (neg) n = -n;
  std::string d = std::to_string(n), out; const char sep = g_lang == Lang::ID ? '.' : ',';
  for (size_t i = 0; i < d.size(); i++) { if (i && (d.size() - i) % 3 == 0) out += sep; out += d[i]; }
  return neg ? "-" + out : out;
}
std::vector<u8> readFile(const std::string& path) {
  std::vector<u8> out; FILE* f = platFopen(path, "rb"); if (!f) return out;
  std::fseek(f, 0, SEEK_END); long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
  if (n > 0) { out.resize(n); if (std::fread(out.data(), 1, n, f) != (size_t)n) out.clear(); }
  std::fclose(f); return out;
}
bool writeFile(const std::string& path, const void* data, size_t n) {
  FILE* f = platFopen(path, "wb"); if (!f) return false;
  bool ok = std::fwrite(data, 1, n, f) == n; std::fclose(f); return ok;
}
bool appendFile(const std::string& path, const std::string& text) {
  if (path.empty()) return false; FILE* f = platFopen(path, "ab"); if (!f) return false;
  bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size(); std::fclose(f); return ok;
}
std::string appDataDir() { return platDataDir(); }
// ---------------------------------------------------------------- i18n
Lang g_lang = Lang::EN;
static const std::unordered_map<std::string, std::string>& idDict() {
  static const std::unordered_map<std::string, std::string> d = {
#include "i18n_id.inc"
  };
  return d;
}
const char* T(const char* en) {
  if (g_lang != Lang::ID) return en;
  auto& d = idDict(); auto it = d.find(en);
  return it == d.end() ? en : it->second.c_str();
}
std::string T(const char* en, std::initializer_list<std::pair<const char*, std::string>> vars) {
  std::string s = T(en);
  for (auto& [k, v] : vars) { std::string key = std::string("{") + k + "}"; size_t p; while ((p = s.find(key)) != std::string::npos) s.replace(p, key.size(), v); }
  return s;
}

// ---------------------------------------------------------------- JSON
namespace {
struct Parser {
  const std::string& s; size_t i = 0; std::string err;
  void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) i++; }
  bool fail(const char* m) { if (err.empty()) err = strf("%s at %zu", m, i); return false; }
  bool value(Json& out) {
    ws(); if (i >= s.size()) return fail("unexpected end");
    char c = s[i];
    if (c == '{') {
      i++; out = Json::object(); ws(); if (i < s.size() && s[i] == '}') { i++; return true; }
      for (;;) {
        ws(); std::string k; if (!string(k)) return false; ws(); if (i >= s.size() || s[i] != ':') return fail("':' expected"); i++;
        Json v; if (!value(v)) return false; out.o[k] = std::move(v); ws();
        if (i < s.size() && s[i] == ',') { i++; continue; } if (i < s.size() && s[i] == '}') { i++; return true; } return fail("',' or '}' expected");
      }
    }
    if (c == '[') {
      i++; out = Json::array(); ws(); if (i < s.size() && s[i] == ']') { i++; return true; }
      for (;;) {
        Json v; if (!value(v)) return false; out.a.push_back(std::move(v)); ws();
        if (i < s.size() && s[i] == ',') { i++; continue; } if (i < s.size() && s[i] == ']') { i++; return true; } return fail("',' or ']' expected");
      }
    }
    if (c == '"') { out.kind = Json::Str; return string(out.s); }
    if (s.compare(i, 4, "true") == 0) { i += 4; out = Json(true); return true; }
    if (s.compare(i, 5, "false") == 0) { i += 5; out = Json(false); return true; }
    if (s.compare(i, 4, "null") == 0) { i += 4; out = Json(); return true; }
    char* end = nullptr; double v = std::strtod(s.c_str() + i, &end);
    if (end == s.c_str() + i) return fail("value expected");
    i = end - s.c_str(); out = Json(v); return true;
  }
  static void utf8(std::string& o, unsigned cp) {
    if (cp < 0x80) o += (char)cp; else if (cp < 0x800) { o += (char)(0xC0 | cp >> 6); o += (char)(0x80 | (cp & 63)); }
    else if (cp < 0x10000) { o += (char)(0xE0 | cp >> 12); o += (char)(0x80 | ((cp >> 6) & 63)); o += (char)(0x80 | (cp & 63)); }
    else { o += (char)(0xF0 | cp >> 18); o += (char)(0x80 | ((cp >> 12) & 63)); o += (char)(0x80 | ((cp >> 6) & 63)); o += (char)(0x80 | (cp & 63)); }
  }
  bool string(std::string& o) {
    if (i >= s.size() || s[i] != '"') return fail("string expected");
    i++;
    while (i < s.size() && s[i] != '"') {
      char c = s[i++];
      if (c != '\\') { o += c; continue; }
      if (i >= s.size()) return fail("bad escape");
      char e = s[i++];
      switch (e) {
        case 'n': o += '\n'; break; case 't': o += '\t'; break; case 'r': o += '\r'; break; case 'b': o += '\b'; break; case 'f': o += '\f'; break;
        case 'u': {
          unsigned cp = std::stoul(s.substr(i, 4), nullptr, 16); i += 4;
          if (cp >= 0xD800 && cp < 0xDC00 && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') { unsigned lo = std::stoul(s.substr(i + 2, 4), nullptr, 16); i += 6; cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); }
          utf8(o, cp); break;
        }
        default: o += e;
      }
    }
    if (i >= s.size()) return fail("unterminated string");
    i++; return true;
  }
};
void write(const Json& j, std::string& o, bool pretty, int ind) {
  auto nl = [&](int d) { if (pretty) { o += '\n'; o.append(d * 1, ' '); } };
  switch (j.kind) {
    case Json::Null: o += "null"; break;
    case Json::Bool: o += j.b ? "true" : "false"; break;
    case Json::Num: { if (std::isfinite(j.n) && j.n == std::floor(j.n) && std::fabs(j.n) < 1e15) o += std::to_string((long long)j.n); else if (std::isfinite(j.n)) o += strf("%.9g", j.n); else o += "0"; break; }
    case Json::Str: {
      o += '"';
      for (unsigned char c : j.s) { if (c == '"') o += "\\\""; else if (c == '\\') o += "\\\\"; else if (c == '\n') o += "\\n"; else if (c == '\r') o += "\\r"; else if (c == '\t') o += "\\t"; else if (c < 0x20) o += strf("\\u%04x", c); else o += (char)c; }
      o += '"'; break;
    }
    case Json::Arr: { o += '['; for (size_t k = 0; k < j.a.size(); k++) { if (k) o += ','; write(j.a[k], o, false, ind); } o += ']'; break; }
    case Json::Obj: {
      o += '{'; bool first = true;
      for (auto& [k, v] : j.o) { if (!first) o += ','; first = false; nl(ind + 1); Json key(k); write(key, o, false, 0); o += ':'; write(v, o, pretty, ind + 1); }
      if (!first) nl(ind); o += '}'; break;
    }
  }
}
}
Json parseJson(const std::string& text, std::string* err) {
  Parser p{ text }; Json out;
  if (!p.value(out)) { if (err) *err = p.err; return Json(); }
  return out;
}
std::string toJson(const Json& j, bool pretty) { std::string o; write(j, o, pretty, 0); return o; }
