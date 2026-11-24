// Skeleton, motions and the database (data/rigstudio.db).
//   position bone P i : fixed translation, children = angle bones
//   angle bone    A j : one 4x4 matrix per animation frame, children = position bones
//   palette slot: 0..nP-1 = position bones, nP+j = angle bone j
#pragma once
#include "core.h"
#include <set>
#include <map>
#include <memory>

struct PBone { float x = 0, y = 0, z = 0; u8 child[10]; PBone() { std::fill(child, child + 10, 255); } };
struct ABone { u8 child[10]; ABone() { std::fill(child, child + 10, 255); } };
struct Skel { std::vector<PBone> p; std::vector<ABone> a; };
std::vector<int> childList(const u8* c);
// aMats: 16 floats per angle bone of the current frame (nullptr = identity); basic: the root transform
std::vector<M4> buildPalette(const Skel& s, const float* aMats, size_t aCount, const M4& basic = ident());

struct Frame { float posY = 0, plusX = 0; std::vector<float> mats; };
struct Anim { std::vector<Frame> frames; int nBones = 0; };

struct TemplateRow { int id = 0; std::string name, nameId, grp; int pBones = 0, aBones = 0, nMotions = 0; double height = 0; };
struct MotionRow {
  int id = 0; std::string label, labelId, kind, subject, fmt; int owner = 0, frames = 0, bones = 0; double ts = 0;
  std::string ownerName, ownerNameId, search;   // search: lower-case English + Indonesian words
};
struct LabelRow { std::string id, label, labelId; int sort = 0; };
struct TemplateData { TemplateRow row; Skel skel; std::array<float, 6> box{}; bool hasBox = false; std::set<int> motions; };

class Database {
public:
  bool open(const std::string& path, std::string& err);
  void close();
  ~Database() { close(); }
  std::vector<TemplateRow> templates;
  std::vector<MotionRow> motions;
  std::vector<LabelRow> groups, kinds;
  std::map<std::string, std::string> meta;
  const TemplateRow* templateById(int id) const;
  const MotionRow* motionById(int id) const;
  bool loadTemplate(int id, TemplateData& out, std::string& err);
  bool loadMotion(const MotionRow& m, Anim& out, std::string& err);
  std::string path;
private:
  struct sqlite3* db = nullptr;
};
bool gunzip(const u8* data, size_t n, std::vector<u8>& out);
bool decodeMotion(const u8* d, size_t n, int frames, int bones, const std::string& fmt, double ts, Anim& out, std::string& err);
std::string groupLabel(const Database& db, const std::string& id);
std::string kindLabel(const Database& db, const std::string& id);
