// skeleton palette, motion codec, database access
#include "data.h"
#include "i18n.h"
#include "json.h"
#include "sqlite3.h"
#include "miniz.h"
#include <cstring>

std::vector<int> childList(const u8* c) { std::vector<int> o; for (int i = 0; i < 10 && c[i] < 255; i++) o.push_back(c[i]); return o; }

std::vector<M4> buildPalette(const Skel& s, const float* aMats, size_t aCount, const M4& basic) {
  const size_t nP = s.p.size(), nA = s.a.size();
  std::vector<M4> pal(nP + nA); std::vector<char> set(nP + nA, 0);
  std::function<void(int, bool, const M4&, int)> visit = [&](int b, bool isPos, const M4& base, int depth) {
    if (depth > 64) return;
    if (isPos) {
      if ((size_t)b >= nP) return;
      const PBone& p = s.p[b]; M4 next = mul(translation(p.x, p.y, p.z), base);
      pal[b] = next; set[b] = 1;
      for (int c : childList(p.child)) visit(c, false, next, depth + 1);
    } else {
      if ((size_t)b >= nA) return;
      M4 a = ident(); if (aMats && (size_t)b * 16 + 16 <= aCount) std::memcpy(a.data(), aMats + b * 16, 64);
      M4 next = mul(a, base); pal[nP + b] = next; set[nP + b] = 1;
      for (int c : childList(s.a[b].child)) visit(c, true, next, depth + 1);
    }
  };
  if (nP) visit(0, true, basic, 0);
  for (size_t i = 0; i < pal.size(); i++) if (!set[i]) pal[i] = basic;
  return pal;
}

// ---------------------------------------------------------------- motion codec
static void matOf(float x, float y, float z, float w, const float t[3], float* o) {
  const float Q[9] = { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), 2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w), 2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y) };
  const float m[16] = { Q[0], Q[3], Q[6], 0, Q[1], Q[4], Q[7], 0, Q[2], Q[5], Q[8], 0, t[0], t[1], t[2], 1 };
  std::memcpy(o, m, 64);
}
bool decodeMotion(const u8* d, size_t n, int frames, int bones, const std::string& fmt, double ts, Anim& out, std::string& err) {
  const bool f32 = fmt == "f"; const double tsc = ts > 0 ? ts : 1.0 / 4096;
  const size_t need = (size_t)frames * (8 + bones * (f32 ? 48 : 14));
  if (n < need) { err = T("Motion data is incomplete ({got} of {need} bytes)", { {"got", std::to_string(n)}, {"need", std::to_string(need)} }); return false; }
  auto rf = [&](size_t o) { float v; std::memcpy(&v, d + o, 4); return v; };
  auto ri = [&](size_t o) { i16 v; std::memcpy(&v, d + o, 2); return v; };
  out.frames.assign(frames, {}); out.nBones = bones;
  size_t o = 0;
  for (int f = 0; f < frames; f++) {
    Frame& F = out.frames[f]; F.posY = rf(o); F.plusX = rf(o + 4); o += 8; F.mats.assign(16 * bones, 0);
    for (int j = 0; j < bones; j++) {
      float* m = F.mats.data() + j * 16;
      if (f32) { float v[12]; for (int i = 0; i < 12; i++) v[i] = rf(o + i * 4); const float mm[16] = { v[0], v[1], v[2], 0, v[3], v[4], v[5], 0, v[6], v[7], v[8], 0, v[9], v[10], v[11], 1 }; std::memcpy(m, mm, 64); o += 48; }
      else {
        float q[4]; for (int k = 0; k < 4; k++) q[k] = ri(o + k * 2) / 32767.f;
        float l = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]); if (l <= 0) l = 1;
        float t[3]; for (int k = 0; k < 3; k++) t[k] = (float)(ri(o + 8 + k * 2) * tsc);
        matOf(q[0] / l, q[1] / l, q[2] / l, q[3] / l, t, m); o += 14;
      }
    }
  }
  return true;
}
bool gunzip(const u8* d, size_t n, std::vector<u8>& out) {
  if (n < 18 || d[0] != 0x1f || d[1] != 0x8b || d[2] != 8) { out.assign(d, d + n); return true; }
  const u8 flg = d[3]; size_t o = 10;
  if (flg & 4) { if (o + 2 > n) return false; o += 2 + (d[o] | d[o + 1] << 8); }
  if (flg & 8) { while (o < n && d[o]) o++; o++; }
  if (flg & 16) { while (o < n && d[o]) o++; o++; }
  if (flg & 2) o += 2;
  if (o >= n) return false;
  u32 isize; std::memcpy(&isize, d + n - 4, 4);
  out.resize(isize);
  size_t got = tinfl_decompress_mem_to_mem(out.data(), out.size(), d + o, n - o - 8, 0);
  if (got == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) return false;
  out.resize(got); return true;
}

// ---------------------------------------------------------------- database
static std::string col(sqlite3_stmt* s, int i) { const unsigned char* t = sqlite3_column_text(s, i); return t ? (const char*)t : ""; }
bool Database::open(const std::string& p, std::string& err) {
  close(); path = p;
  if (sqlite3_open_v2(p.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) { err = db ? sqlite3_errmsg(db) : "sqlite"; close(); return false; }
  auto each = [&](const char* sql, const std::function<void(sqlite3_stmt*)>& fn) -> bool {
    sqlite3_stmt* s = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &s, nullptr) != SQLITE_OK) { err = sqlite3_errmsg(db); return false; }
    while (sqlite3_step(s) == SQLITE_ROW) fn(s);
    sqlite3_finalize(s); return true;
  };
  bool ok = each("select key, value from meta", [&](sqlite3_stmt* s) { meta[col(s, 0)] = col(s, 1); })
    && each("select id, label, label_id, sort from grp order by sort", [&](sqlite3_stmt* s) { groups.push_back({ col(s, 0), col(s, 1), col(s, 2), sqlite3_column_int(s, 3) }); })
    && each("select id, label, label_id, sort from kind order by sort", [&](sqlite3_stmt* s) { kinds.push_back({ col(s, 0), col(s, 1), col(s, 2), sqlite3_column_int(s, 3) }); })
    && each("select id, name, name_id, grp, p_bones, a_bones, height, n_motions from template order by id", [&](sqlite3_stmt* s) {
      templates.push_back({ sqlite3_column_int(s, 0), col(s, 1), col(s, 2), col(s, 3), sqlite3_column_int(s, 4), sqlite3_column_int(s, 5), sqlite3_column_int(s, 7), sqlite3_column_double(s, 6) }); })
    && each("select id, label, label_id, kind, subject, owner, frames, bones, fmt, ts from motion order by id", [&](sqlite3_stmt* s) {
      MotionRow m; m.id = sqlite3_column_int(s, 0); m.label = col(s, 1); m.labelId = col(s, 2); m.kind = col(s, 3); m.subject = col(s, 4);
      m.owner = sqlite3_column_int(s, 5); m.frames = sqlite3_column_int(s, 6); m.bones = sqlite3_column_int(s, 7); m.fmt = col(s, 8); m.ts = sqlite3_column_double(s, 9);
      motions.push_back(std::move(m)); });
  if (!ok) { close(); return false; }
  std::map<int, const TemplateRow*> byId; for (auto& t : templates) byId[t.id] = &t;
  auto lab = [](const std::vector<LabelRow>& v, const std::string& id) { for (auto& l : v) if (l.id == id) return l.label + " " + l.labelId; return id; };
  for (auto& m : motions) {
    auto it = byId.find(m.owner); if (it != byId.end()) { m.ownerName = it->second->name; m.ownerNameId = it->second->nameId; }
    m.search = lower(m.label + " " + m.labelId + " " + m.ownerName + " " + m.ownerNameId + " " + lab(kinds, m.kind) + " " + lab(groups, m.subject));
  }
  return true;
}
void Database::close() { if (db) sqlite3_close(db); db = nullptr; templates.clear(); motions.clear(); groups.clear(); kinds.clear(); meta.clear(); }
const TemplateRow* Database::templateById(int id) const { for (auto& t : templates) if (t.id == id) return &t; return nullptr; }
const MotionRow* Database::motionById(int id) const {
  auto it = std::lower_bound(motions.begin(), motions.end(), id, [](const MotionRow& m, int v) { return m.id < v; });
  return it != motions.end() && it->id == id ? &*it : nullptr;
}
bool Database::loadTemplate(int id, TemplateData& out, std::string& err) {
  const TemplateRow* r = templateById(id); if (!r || !db) { err = "template"; return false; }
  out = {}; out.row = *r;
  sqlite3_stmt* s = nullptr;
  sqlite3_prepare_v2(db, "select skel, box from template where id = ?", -1, &s, nullptr); sqlite3_bind_int(s, 1, id);
  std::string skel, box; if (sqlite3_step(s) == SQLITE_ROW) { skel = col(s, 0); box = col(s, 1); } sqlite3_finalize(s);
  Json k = parseJson(skel, &err); if (k.isNull()) return false;
  for (auto& p : k["p"].a) { PBone b; b.x = (float)p[0].num(); b.y = (float)p[1].num(); b.z = (float)p[2].num(); size_t i = 0; for (auto& c : p[3].a) if (i < 10) b.child[i++] = (u8)c.num(); out.skel.p.push_back(b); }
  for (auto& a : k["a"].a) { ABone b; size_t i = 0; for (auto& c : a.a) if (i < 10) b.child[i++] = (u8)c.num(); out.skel.a.push_back(b); }
  Json bx = parseJson(box); if (bx.size() == 6) { for (int i = 0; i < 6; i++) out.box[i] = (float)bx[i].num(); out.hasBox = true; }
  sqlite3_prepare_v2(db, "select motion_id from template_motion where template_id = ?", -1, &s, nullptr); sqlite3_bind_int(s, 1, id);
  while (sqlite3_step(s) == SQLITE_ROW) out.motions.insert(sqlite3_column_int(s, 0));
  sqlite3_finalize(s);
  return true;
}
bool Database::loadMotion(const MotionRow& m, Anim& out, std::string& err) {
  if (!db) return false;
  sqlite3_stmt* s = nullptr; std::vector<u8> raw;
  sqlite3_prepare_v2(db, "select data from motion where id = ?", -1, &s, nullptr); sqlite3_bind_int(s, 1, m.id);
  if (sqlite3_step(s) == SQLITE_ROW) { const u8* b = (const u8*)sqlite3_column_blob(s, 0); int n = sqlite3_column_bytes(s, 0); if (!gunzip(b, n, raw)) err = "gzip"; }
  sqlite3_finalize(s);
  if (raw.empty()) { if (err.empty()) err = T("Motion data unavailable ({status})", { {"status", "db"} }); return false; }
  return decodeMotion(raw.data(), raw.size(), m.frames, m.bones, m.fmt, m.ts, out, err);
}
std::string groupLabel(const Database& db, const std::string& id) { for (auto& g : db.groups) if (g.id == id) return g_lang == Lang::ID ? g.labelId : g.label; return id; }
std::string kindLabel(const Database& db, const std::string& id) { for (auto& g : db.kinds) if (g.id == id) return g_lang == Lang::ID ? g.labelId : g.label; return id; }
