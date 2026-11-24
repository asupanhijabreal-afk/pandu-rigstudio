// Session: the work survives closing the app and changing the language.
//   %LOCALAPPDATA%\PanduRigStudio\session\
//     current\state.json    model choice, placement, template, markers / joints, rig settings, motion + frame, weight paint,
//                           camera, tab (saved every second when it changes, and on exit)
//     current\heavy.bin     bone slots + painted weights (after the rig and after edits): the rig comes back without
//                           being computed again
//     files\<id>\...        copies of the imported model files
//     history\<id>\         snapshots (state, heavy, thumbnail): Save snapshot, automatic after every Auto-Rig
//   Export / import: .rigsession (container: "RIGSESS1", JSON header, binary chunks)
#include "app.h"
#include "json.h"
#include "imgui.h"
#include "gl.h"
#include "stb_image.h"
#include "stb_image_write.h"
#include "platform.h"
#include <cstring>
#include <ctime>
#include <filesystem>
namespace fs = std::filesystem;
static std::string U(const fs::path& p) { auto u = p.u8string(); return std::string(u.begin(), u.end()); }

static std::string root() { std::string d = appDataDir() + "/session"; fs::create_directories(fs::u8path(d)); return d; }
static std::string cur() { std::string d = root() + "/current"; fs::create_directories(fs::u8path(d)); return d; }
static std::string lastState, status; static int lastHeavyKey = -1, lastHeavyVer = -1; static double heavyDue = 0, lastTick = 0; static bool ready = false, restoring = false;
static std::string fileSetDir;   // copies of the model files of the current session
static std::vector<std::string> fileSetPaths;
static const char* tr(const char* s) { return T(s); }
static void logTo(const std::string& log, const std::string& s) { appendFile(log, s); }

// ---------------------------------------------------------------- what is saved
static Json v3(V3 v) { Json a = Json::array(); a.push((double)v.x); a.push((double)v.y); a.push((double)v.z); return a; }
static V3 tov(const Json& a) { return { (float)a[0].num(), (float)a[1].num(), (float)a[2].num() }; }
static Json stateJson() {
  Json s = Json::object(); s.set("v", 1); if (!A.hasModel) return s;
  Json files = Json::array(); for (auto& p : fileSetPaths) files.push(p); s.set("files", files); s.set("modelIndex", A.modelIndex); s.set("model", A.imported.name);
  Json pl = Json::object(); pl.set("rotY", (double)A.place.rotY); pl.set("rotX", (double)A.place.rotX); pl.set("autoScale", A.place.autoScale); pl.set("scale", (double)A.place.scale); pl.set("autoFace", A.place.autoFace); pl.set("hasOffset", A.place.hasOffset); pl.set("offset", v3(A.place.offset)); s.set("place", pl);
  s.set("tplId", A.tplId); if (const TemplateRow* t = A.db.templateById(A.tplId)) s.set("tplName", t->name);   // the name: ids differ between databases
  Json mk = Json::object(); for (auto& [k, p] : A.markers) mk.set(k, v3(p)); s.set("markers", mk);
  // the placement frame the markers and joints were placed in (it depends on the template's size): restored into the new one
  { Json fr = Json::array(); const V3 c0 = A.T ? A.T->jcenter : V3{}; for (double x : { (double)c0.x, (double)(A.T ? A.T->min.y : 0.f), (double)c0.z, (double)A.placed.scale }) fr.push(x); s.set("frame", fr); }
  s.set("symmetry", A.symmetry); s.set("hideMarkers", A.hideMarkers);
  s.set("stage", A.stage == Stage::Markers ? "markers" : A.stage == Stage::Joints ? "joints" : A.stage == Stage::Rigged ? "rigged" : "empty");
  Json js = Json::array(); for (auto& p : A.joints) js.push(v3(p)); s.set("joints", js);
  Json aj = Json::array(); for (auto& p : A.autoJoints) aj.push(v3(p)); s.set("autoJoints", aj);
  s.set("soft", A.soft); s.set("smooth", A.smooth); s.set("showBones", A.showBones); s.set("boneColours", A.boneColours); s.set("ghost", A.ghost);
  if (A.rigged && A.motion) { Json m = Json::object(); m.set("id", A.motion->id); m.set("label", A.motion->label); m.set("owner", A.motion->ownerName); m.set("frame", A.frame); m.set("playing", A.playing); s.set("motion", m); }
  if (A.rigged) s.set("wp", wpJson());
  Json c = Json::object(); c.set("target", v3(A.cam.target)); c.set("yaw", (double)A.cam.yaw); c.set("pitch", (double)A.cam.pitch); c.set("dist", (double)A.cam.dist); c.set("zoom", (double)A.cam.zoom); c.set("ortho", A.cam.ortho); s.set("camera", c);
  s.set("tab", A.tab);
  return s;
}
static std::vector<u8> heavyBlob() {
  std::vector<u8> o; if (!A.rigged) return o;
  auto put = [&](const void* d, size_t n) { o.insert(o.end(), (const u8*)d, (const u8*)d + n); };
  put("RSH1", 4); u32 n = (u32)A.slots.size(); put(&n, 4);
  for (size_t i = 0; i < A.slots.size(); i++) { u32 nv = (u32)A.slots[i].size(); put(&nv, 4); put(A.slots[i].data(), nv * 2); put(A.weights[i].b.data(), nv * 8); put(A.weights[i].w.data(), nv * 16); }
  return o;
}
static bool parseHeavy(const std::vector<u8>& d, std::vector<std::vector<u16>>& slots, std::vector<Weights>& w) {
  if (d.size() < 8 || std::memcmp(d.data(), "RSH1", 4)) return false;
  size_t o = 4; u32 n; std::memcpy(&n, &d[o], 4); o += 4; slots.assign(n, {}); w.assign(n, {});
  for (u32 i = 0; i < n; i++) {
    if (o + 4 > d.size()) return false; u32 nv; std::memcpy(&nv, &d[o], 4); o += 4; if (o + (size_t)nv * 26 > d.size()) return false;
    slots[i].resize(nv); std::memcpy(slots[i].data(), &d[o], nv * 2); o += nv * 2; w[i].b.resize(nv * 4); std::memcpy(w[i].b.data(), &d[o], nv * 8); o += nv * 8; w[i].w.resize(nv * 4); std::memcpy(w[i].w.data(), &d[o], nv * 16); o += nv * 16;
  }
  return true;
}
// copies of the model files (so the session does not depend on where they were)
static void keepFiles() {
  if (A.files.sources.empty()) return;
  std::string key; for (auto& p : A.files.sources) { std::error_code ec; key += p + std::to_string(fs::file_size(fs::u8path(p), ec)); }
  size_t h = std::hash<std::string>{}(key); std::string dir = root() + "/files/" + strf("%016zx", h);
  if (dir == fileSetDir) return;
  bool already = A.files.sources.size() && A.files.sources[0].rfind(root(), 0) == 0;   // opened from the store itself
  std::vector<std::string> out;
  if (already) out = A.files.sources;
  else { fs::create_directories(fs::u8path(dir)); for (auto& p : A.files.sources) { fs::path src = fs::u8path(p), dst = fs::u8path(dir) / src.filename(); std::error_code ec; if (!fs::exists(dst)) fs::copy_file(src, dst, ec); out.push_back(U(dst)); } }
  fileSetDir = already ? U(fs::u8path(out[0]).parent_path()) : dir; fileSetPaths = out;
}
static void gcFiles() {
  std::set<std::string> used; if (!fileSetDir.empty()) used.insert(U(fs::u8path(fileSetDir).filename()));
  std::error_code ec;
  for (auto& e : fs::directory_iterator(fs::u8path(root() + "/history"), ec)) { auto d = readFile(U((e.path() / "state.json"))); Json s = parseJson(std::string(d.begin(), d.end())); if (s["files"].size()) used.insert(U(fs::u8path(s["files"][0].str()).parent_path().filename())); }
  for (auto& e : fs::directory_iterator(fs::u8path(root() + "/files"), ec)) if (!used.count(U(e.path().filename()))) fs::remove_all(e.path(), ec);
}
void sessSave(bool heavyToo) {
  if (!ready || restoring) return;
  if (A.hasModel) keepFiles();
  std::string s = toJson(stateJson(), true);
  if (s != lastState) { writeFile(cur() + "/state.json", s.data(), s.size()); lastState = s; status = T("Saved automatically at {time}", { {"time", [] { char b[16]; std::time_t t = std::time(nullptr); std::strftime(b, sizeof b, "%H:%M:%S", std::localtime(&t)); return std::string(b); }()} }); }
  if (heavyToo) { auto h = heavyBlob(); if (h.empty()) fs::remove(fs::u8path(cur() + "/heavy.bin")); else writeFile(cur() + "/heavy.bin", h.data(), h.size()); lastHeavyKey = A.rigId; lastHeavyVer = A.wp.ver; }
}
static void addHistory(const std::string& name, bool automatic);
void sessTick() {
  if (!ready || restoring) return;
  double t = platTime();
  if (A.rigged && (A.rigId != lastHeavyKey || A.wp.ver != lastHeavyVer)) {
    if (!heavyDue) heavyDue = t + 1.5;
    if (t >= heavyDue) { bool newRig = A.rigId != lastHeavyKey && lastHeavyKey >= 0; sessSave(true); heavyDue = 0; if (newRig) addHistory(tr("Auto-Rig done"), true); }
  }
  if (t - lastTick >= 1) { lastTick = t; sessSave(false); }
}

// ---------------------------------------------------------------- restore
static bool restoreFrom(const std::string& dir) {
  auto d = readFile(dir + "/state.json"); Json s = parseJson(std::string(d.begin(), d.end()));
  if (!s["files"].size()) return false;
  restoring = true;
  std::vector<std::string> files; for (auto& f : s["files"].a) files.push_back(f.str());
  for (auto& f : files) if (!fs::exists(fs::u8path(f))) { restoring = false; A.toast(tr("The files of the last session are no longer stored; open the model again."), true); return false; }
  // the template by name (ids differ between databases, e.g. the original and the clean one); a session without a name
  // trusts its id only in the original database. No match: the model comes back without that template's rig.
  { int tid = (int)s["tplId"].num(); const std::string tn = s["tplName"].str();
    if (!tn.empty()) { tid = 0; for (auto& t : A.db.templates) if (t.name == tn) { tid = t.id; break; } }
    else if (A.db.meta.count("edition") && A.db.meta.at("edition") == "clean") tid = 0;
    if (tid > 0) loadTemplate(tid); }
  A.soft = s["soft"].boolean(true); A.smooth = (int)s["smooth"].num(2); A.showBones = s["showBones"].boolean(true); A.ghost = s["ghost"].boolean(true);
  if (!openFiles(files)) { restoring = false; return false; }
  if ((int)s["modelIndex"].num() > 0) openModel((int)s["modelIndex"].num());
  fileSetPaths = files; fileSetDir = U(fs::u8path(files[0]).parent_path());
  const Json& pl = s["place"];
  if (pl.kind == Json::Obj) { A.place.rotY = (float)pl["rotY"].num(); A.place.rotX = (float)pl["rotX"].num(); A.place.autoScale = pl["autoScale"].boolean(true); A.place.scale = (float)pl["scale"].num(1); A.place.autoFace = pl["autoFace"].boolean(true); A.place.hasOffset = pl["hasOffset"].boolean(false); A.place.offset = tov(pl["offset"]); doPlace(); }
  // markers / joints were saved in the placement of their template; map them into the current one (another template or
  // database: another size). An old session without the frame in the clean database: its points are not trusted.
  const Json& fr = s["frame"]; const bool hasFrame = fr.size() == 4 && fr[3].num() > 0;
  const bool trustPts = hasFrame || !(A.db.meta.count("edition") && A.db.meta.at("edition") == "clean");
  auto remap = [&](V3 p) {
    if (!hasFrame) return p;
    const V3 r0{ (float)fr[0].num(), (float)fr[1].num(), (float)fr[2].num() }, r1{ A.T ? A.T->jcenter.x : 0.f, A.T ? A.T->min.y : 0.f, A.T ? A.T->jcenter.z : 0.f };
    const V3 off = A.place.hasOffset ? A.place.offset : V3{}; const float k = A.placed.scale / (float)fr[3].num();
    return r1 + off + (p - r0 - off) * k;
  };
  A.markers.clear(); if (trustPts) for (auto& [k, p] : s["markers"].o) A.markers[k] = remap(tov(p));
  A.symmetry = s["symmetry"].boolean(true); A.hideMarkers = s["hideMarkers"].boolean(false);
  A.active.clear(); for (auto& m : HUMAN_MARKERS) if (!A.markers.count(m.id)) { A.active = m.id; break; }
  std::vector<V3> joints; if (trustPts) for (auto& p : s["joints"].a) joints.push_back(remap(tov(p)));
  std::vector<V3> autoJ; if (trustPts) for (auto& p : s["autoJoints"].a) autoJ.push_back(remap(tov(p)));
  const std::string stage = s["stage"].str();
  if ((stage == "joints" || stage == "rigged") && A.T && joints.size() == A.T->joints.size()) { A.joints = joints; A.autoJoints = autoJ.size() == joints.size() ? autoJ : joints; A.stage = Stage::Joints; }
  if (stage == "rigged" && A.stage == Stage::Joints) {
    RigResult r; r.joints = A.joints; auto hv = readFile(dir + "/heavy.bin");
    bool ok = parseHeavy(hv, r.slots, r.weights) && r.slots.size() == A.placed.parts.size();
    for (size_t i = 0; ok && i < r.slots.size(); i++) ok = r.slots[i].size() == A.placed.parts[i].nv();
    if (ok) { r.fit = fitBind(*A.T, A.joints); finishRig(r); }   // the saved slots and painted weights: nothing is computed again
    else { restoring = false; startAutoRig(); restoring = true; }
  }
  A.boneColours = s["boneColours"].boolean(false); boneColoursRefresh();
  // the motion: its id when the label matches (same database), else by label and template name
  const MotionRow* sm = nullptr;
  if (A.rigged && s["motion"].kind == Json::Obj) {
    const std::string ml = s["motion"]["label"].str(), mo = s["motion"]["owner"].str();
    sm = A.db.motionById((int)s["motion"]["id"].num());
    if (sm && !ml.empty() && sm->label != ml) sm = nullptr;
    if (!sm && !ml.empty()) for (auto& mm : A.db.motions) if (mm.label == ml && mm.ownerName == mo) { sm = &mm; break; }
    if (ml.empty() && A.db.meta.count("edition") && A.db.meta.at("edition") == "clean") sm = nullptr;   // an old session: its ids are the original database's
  }
  if (sm) { if (const MotionRow* m = sm) { playMotion(*m); A.frame = std::min((int)s["motion"]["frame"].num(), (int)A.anim.frames.size() - 1); A.playing = s["motion"]["playing"].boolean(false); } }
  if (A.rigged) wpApply(s["wp"]);
  const Json& c = s["camera"];
  if (c.kind == Json::Obj) { A.cam.target = tov(c["target"]); A.cam.yaw = (float)c["yaw"].num(); A.cam.pitch = (float)c["pitch"].num(); A.cam.dist = (float)c["dist"].num(2); A.cam.zoom = (float)c["zoom"].num(1); A.cam.ortho = c["ortho"].boolean(false); }
  A.tab = A.rigged ? (int)s["tab"].num(0) : 0;
  restoring = false; lastState = toJson(stateJson(), true); lastHeavyKey = A.rigId; lastHeavyVer = A.wp.ver;
  return true;
}
void sessStart() {
  ready = true; lastHeavyKey = A.rigId; lastHeavyVer = A.wp.ver;
  if (fs::exists(fs::u8path(cur() + "/state.json")) && restoreFrom(cur())) A.toast(tr("Session restored"));
}

// ---------------------------------------------------------------- history
struct Entry { std::string id, name, model, stage; bool automatic = false; long long time = 0; unsigned tex = 0; };
static std::vector<Entry> entries; static bool open = false; static char nameIn[96] = "";
static std::string hist() { std::string d = root() + "/history"; fs::create_directories(fs::u8path(d)); return d; }
static void thumbTo(const std::string& path) {
  int w = (int)A.vw, h = (int)A.vh; if (w < 10 || h < 10) return; std::vector<u8> px((size_t)w * h * 4);
  glPixelStorei(GL_PACK_ALIGNMENT, 1); glReadPixels((int)A.vx, (int)A.vy, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  const int tw = 200, th = std::max(60, h * tw / w); std::vector<u8> t((size_t)tw * th * 4);
  for (int y = 0; y < th; y++) for (int x = 0; x < tw; x++) { int sx = x * w / tw, sy = (th - 1 - y) * h / th; std::memcpy(&t[((size_t)y * tw + x) * 4], &px[((size_t)sy * w + sx) * 4], 4); t[((size_t)y * tw + x) * 4 + 3] = 255; }
  stbi_write_png(path.c_str(), tw, th, 4, t.data(), tw * 4);
}
static void loadList() {
  for (auto& e : entries) if (e.tex) glDeleteTextures(1, &e.tex);
  entries.clear(); std::error_code ec;
  for (auto& d : fs::directory_iterator(fs::u8path(hist()), ec)) {
    auto m = readFile(U((d.path() / "meta.json"))); Json j = parseJson(std::string(m.begin(), m.end())); if (j.kind != Json::Obj) continue;
    Entry e; e.id = U(d.path().filename()); e.name = j["name"].str(); e.model = j["model"].str(); e.stage = j["stage"].str(); e.automatic = j["auto"].boolean(); e.time = (long long)j["time"].num();
    int w, h, n; std::string tp = U((d.path() / "thumb.png")); if (stbi_uc* px = stbi_load(tp.c_str(), &w, &h, &n, 4)) { glGenTextures(1, &e.tex); glBindTexture(GL_TEXTURE_2D, e.tex); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px); stbi_image_free(px); }
    entries.push_back(e);
  }
  std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.time > b.time; });
}
static void addHistory(const std::string& name, bool automatic) {
  if (!A.hasModel) { if (!automatic) A.toast(tr("Nothing to save yet: open a model first"), true); return; }
  sessSave(true);
  long long now = (long long)std::time(nullptr); std::string id = strf("h%lld", now * 1000 + (long long)(platTime() * 1000) % 1000), d = hist() + "/" + id; fs::create_directories(fs::u8path(d));
  std::error_code ec; fs::copy_file(fs::u8path(cur() + "/state.json"), fs::u8path(d + "/state.json"), ec); if (fs::exists(fs::u8path(cur() + "/heavy.bin"))) fs::copy_file(fs::u8path(cur() + "/heavy.bin"), fs::u8path(d + "/heavy.bin"), ec);
  thumbTo(d + "/thumb.png");
  Json m = Json::object(); m.set("name", name.empty() ? std::string(tr("Snapshot")) : name); m.set("model", A.imported.name); m.set("stage", A.rigged ? "rigged" : A.stage == Stage::Joints ? "joints" : "markers"); m.set("auto", automatic); m.set("time", (double)now);
  std::string t = toJson(m, true); writeFile(d + "/meta.json", t.data(), t.size());
  // keep the last 15 automatic snapshots
  loadList(); int autos = 0; for (auto& e : entries) if (e.automatic && ++autos > 15) fs::remove_all(fs::u8path(hist() + "/" + e.id), ec);
  loadList();
  if (!automatic) A.toast(T("Saved: {name}", { {"name", name.empty() ? std::string(tr("Snapshot")) : name} }));
}
static void openEntry(const std::string& id) {
  std::string d = hist() + "/" + id; std::error_code ec;
  fs::copy_file(fs::u8path(d + "/state.json"), fs::u8path(cur() + "/state.json"), fs::copy_options::overwrite_existing, ec);
  if (fs::exists(fs::u8path(d + "/heavy.bin"))) fs::copy_file(fs::u8path(d + "/heavy.bin"), fs::u8path(cur() + "/heavy.bin"), fs::copy_options::overwrite_existing, ec); else fs::remove(fs::u8path(cur() + "/heavy.bin"), ec);
  ready = false; if (restoreFrom(cur())) A.toast(tr("Session restored")); ready = true;
}
static void newSession() {
  std::error_code ec; fs::remove(fs::u8path(cur() + "/state.json"), ec); fs::remove(fs::u8path(cur() + "/heavy.bin"), ec);
  // relaunch the program empty (simplest way to reset every module)
  ready = false; platRestart();
}
// .rigsession: "RIGSESS1", u32 header length, JSON header, chunks (files, heavy)
static bool exportEntry(const std::string& id, const std::string& path) {
  std::string d = hist() + "/" + id; auto st = readFile(d + "/state.json"), mt = readFile(d + "/meta.json"); Json s = parseJson(std::string(st.begin(), st.end())), m = parseJson(std::string(mt.begin(), mt.end()));
  std::vector<std::vector<u8>> chunks; Json head = Json::object(); head.set("format", "rigsession"); head.set("v", 1); head.set("app", "native"); head.set("name", m["name"]); head.set("time", m["time"]); head.set("state", s);
  Json files = Json::array(); for (auto& f : s["files"].a) { Json e = Json::object(); fs::path p = fs::u8path(f.str()); e.set("name", U(p.filename())); e.set("path", U(p.filename())); e.set("type", ""); e.set("chunk", (double)chunks.size()); chunks.push_back(readFile(f.str())); files.push(e); }
  head.set("files", files);
  auto hv = readFile(d + "/heavy.bin"); if (!hv.empty()) { head.set("heavyNative", (double)chunks.size()); chunks.push_back(hv); }
  Json sizes = Json::array(); for (auto& c : chunks) sizes.push((double)c.size()); head.set("chunks", sizes);
  std::string js = toJson(head); u32 n = (u32)js.size();
  FILE* f = platFopen(path, "wb"); if (!f) return false;
  std::fwrite("RIGSESS1", 1, 8, f); std::fwrite(&n, 4, 1, f); std::fwrite(js.data(), 1, js.size(), f); for (auto& c : chunks) std::fwrite(c.data(), 1, c.size(), f); std::fclose(f);
  return true;
}
static bool importFile(const std::string& path) {
  auto d = readFile(path); if (d.size() < 12 || std::memcmp(d.data(), "RIGSESS1", 8)) { A.toast(tr("Not a RigStudio session file"), true); return false; }
  u32 n; std::memcpy(&n, &d[8], 4); Json head = parseJson(std::string((const char*)&d[12], n)); size_t off = 12 + n;
  std::vector<std::pair<size_t, size_t>> ch; for (auto& c : head["chunks"].a) { size_t sz = (size_t)c.num(); ch.push_back({ off, sz }); off += sz; }
  std::string id = strf("h%lld", (long long)std::time(nullptr) * 1000 + 7), dir = hist() + "/" + id, fdir = root() + "/files/" + id; fs::create_directories(fs::u8path(dir)); fs::create_directories(fs::u8path(fdir));
  Json st = head["state"]; Json files = Json::array();
  for (auto& f : head["files"].a) { auto [o, sz] = ch[(size_t)f["chunk"].num()]; std::string p = fdir + "/" + f["name"].str(); writeFile(p, &d[o], sz); files.push(p); }
  if (head["app"].str() != "native") {   // a session from another build: same choices, the rig is computed again
    Json s = Json::object(); s.set("v", 1); s.set("files", files); s.set("modelIndex", st["model"]["index"].num(0));
    for (auto& [k, p] : st["markers"].o) { (void)k; (void)p; } s.set("markers", st["markers"]); s.set("symmetry", st["symmetry"]); s.set("stage", st["stage"].str() == "rigged" ? "joints" : st["stage"].str()); s.set("joints", st["joints"]); s.set("soft", st["soft"]);
    st = s;
  } else st.set("files", files);
  std::string t = toJson(st, true); writeFile(dir + "/state.json", t.data(), t.size());
  if (head.has("heavyNative")) { auto [o, sz] = ch[(size_t)head["heavyNative"].num()]; writeFile(dir + "/heavy.bin", &d[o], sz); }
  Json m = Json::object(); m.set("name", head["name"].str(U(fs::u8path(path).stem()))); m.set("model", st["model"].str()); m.set("stage", st["stage"].str()); m.set("auto", false); m.set("time", (double)std::time(nullptr));
  t = toJson(m, true); writeFile(dir + "/meta.json", t.data(), t.size());
  loadList(); A.toast(T("Session imported: {name}", { {"name", m["name"].str()} }));
  return true;
}
void sessOpenWindow() { loadList(); open = true; }
void sessWindow() {
  if (!open) return;
  ImGuiIO& io = ImGui::GetIO(); ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x / 2, io.DisplaySize.y / 2), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f)); ImGui::SetNextWindowSize(ImVec2(std::min(px(600), io.DisplaySize.x - px(12)), std::min(px(560), io.DisplaySize.y - px(60))), ImGuiCond_Appearing);
  if (!ImGui::Begin(tr("Session & history"), &open, ImGuiWindowFlags_NoCollapse)) { ImGui::End(); return; }
  Hint(tr("Your work is saved automatically and comes back after a reload, after closing the app and after changing the language. Save a snapshot to keep a version you can go back to."));
  ImGui::TextDisabled("%s", status.empty() ? tr("Autosave is on") : status.c_str());
  ImGui::SetNextItemWidth(std::min(px(300), ImGui::GetContentRegionAvail().x)); ImGui::InputTextWithHint("##nm", tr("name (optional)"), nameIn, sizeof nameIn); Flow(tr("💾 Save snapshot"));
  if (Primary(tr("💾 Save snapshot"))) { addHistory(nameIn, false); nameIn[0] = 0; }
  if (ImGui::Button(tr("📂 Import session…"))) platOpen(FileKind::Session, false, [](const std::vector<std::string>& f) { if (!f.empty()) importFile(f[0]); }); Flow(tr("🆕 New session"));
  if (ImGui::Button(tr("🆕 New session"))) ImGui::OpenPopup("##new");
  if (ImGui::BeginPopup("##new")) { ImGui::TextWrapped("%s", tr("Start a new, empty session? The current work stays in the History only if you saved it.")); if (Primary("OK")) newSession(); ImGui::SameLine(); if (ImGui::Button(tr("Close"))) ImGui::CloseCurrentPopup(); ImGui::EndPopup(); }
  ImGui::Separator(); ImGui::TextDisabled("%s", tr("History"));
  if (entries.empty()) ImGui::TextDisabled("%s", tr("No snapshots yet."));
  std::string del, opn, exp;
  for (auto& e : entries) {
    ImGui::PushID(e.id.c_str());
    if (e.tex) ImGui::Image((ImTextureID)(intptr_t)e.tex, ImVec2(px(92), px(58))); else ImGui::Dummy(ImVec2(px(92), px(58)));
    ImGui::SameLine(); ImGui::BeginGroup(); ImGui::TextUnformatted(e.name.c_str());
    char tb[32]; std::time_t tt = (std::time_t)e.time; std::strftime(tb, sizeof tb, "%Y-%m-%d %H:%M", std::localtime(&tt));
    std::map<std::string, const char*> SN = { {"markers", "markers"}, {"joints", "joints"}, {"rigged", "rigged"} };
    ImGui::TextDisabled("%s · %s%s%s", tb, e.model.c_str(), SN.count(e.stage) ? (std::string(" · ") + tr(SN[e.stage])).c_str() : "", e.automatic ? (std::string(" · ") + tr("automatic")).c_str() : "");
    if (Primary(tr("Open"))) opn = e.id; ImGui::SameLine(); if (ImGui::Button("⬇")) exp = e.id; if (ImGui::IsItemHovered() && !A.touch) ImGui::SetTooltip("%s", tr("Download as a .rigsession file")); ImGui::SameLine(); if (ImGui::Button("🗑")) del = e.id;
    ImGui::EndGroup(); ImGui::Separator(); ImGui::PopID();
  }
  ImGui::End();
  std::error_code ec;
  if (!del.empty()) { fs::remove_all(fs::u8path(hist() + "/" + del), ec); gcFiles(); loadList(); }
  if (!exp.empty()) platSave(FileKind::Session, "session.rigsession", [exp](const std::string& p) { bool ok = exportEntry(exp, p); A.toast(ok ? std::string(tr("Saved")) : std::string(tr("Export")), !ok); return ok; });
  if (!opn.empty()) { open = false; openEntry(opn); }
}

// ---------------------------------------------------------------- automation (tests)
void sessAuto(const std::string& actions, const std::string& log) {
  size_t i = 0;
  while (i <= actions.size()) {
    size_t j = actions.find(',', i); if (j == std::string::npos) j = actions.size();
    std::string a = actions.substr(i, j - i), k = a.substr(0, a.find('=')), v = a.find('=') == std::string::npos ? "" : a.substr(a.find('=') + 1); i = j + 1;
    if (k == "save") sessSave(true);
    else if (k == "snapshot") { addHistory(v, false); logTo(log, strf("snapshots: %zu\n", entries.size())); }
    else if (k == "export" && !entries.empty()) logTo(log, std::string(exportEntry(entries[0].id, v) ? "session export ok\n" : "session export failed\n"));
    else if (k == "import") logTo(log, std::string(importFile(v) ? "session import ok\n" : "session import failed\n"));
    else if (k == "state") {
      double sum = 0; for (auto& W : A.weights) for (size_t q = 0; q < W.w.size(); q += 7) sum += W.w[q] * (W.b[q] + 1);
      logTo(log, strf("model %s, stage %d, markers %zu, rigged %d, motion %d, frame %d, wp on %d tpose %d bone %d, tab %d, weights %.3f, cam %.2f %.2f %.2f\n", A.imported.name.c_str(), (int)A.stage, A.markers.size(), (int)A.rigged, A.motion ? A.motion->id : -1, A.frame, (int)A.wp.on, (int)A.wp.tpose, A.wp.bone, A.tab, sum, A.cam.yaw, A.cam.pitch, A.cam.dist));
    }
  }
}
