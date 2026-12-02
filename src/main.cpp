// Pandu RigStudio: the Auto-Rig workflow with a GPU-skinned OpenGL view and Dear ImGui.
//   1. Model  2. Skeleton template  3. Markers  4. Rig  |  motion library (Rig test buttons)  |  3D view (Blender navigation)
// Automation / tests:  RigStudio.exe --model <file> [--template "Human 01"] [--guess] [--rig] [--motion <id>|walk|run|jump|idle]
//                       [--frame N] [--view front|side] [--shot out.png] [--exit] [--lang id|en] [--size 1500x950]
#include "core.h"
#include "i18n.h"
#include "json.h"
#include "data.h"
#include "model.h"
#include "autorig.h"
#include "fbx_anim.h"
#include "render.h"
#include "gl.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_opengl3.h"
#include "stb_image_write.h"
#include <atomic>
#include <cstring>
#include <chrono>
#include <mutex>
#include <optional>
#include <thread>
#include "platform.h"
#include "everyday.inc"
#include "app.h"

// ---------------------------------------------------------------- state (app.h)
App A;

static std::string shownName(const TemplateRow& r) { return g_lang == Lang::ID && !r.nameId.empty() ? r.nameId : r.name; }
static std::string motionLabel(const MotionRow& m) { return g_lang == Lang::ID && !m.labelId.empty() ? m.labelId : m.label; }
static const char* L(const char* en) { return T(en); }

static void settingsSave() { Json s = Json::object(); s.set("lang", g_lang == Lang::ID ? "id" : "en"); s.set("layout", A.layoutPref); s.set("navFree", A.navFree); std::string t = toJson(s, true); writeFile(appDataDir() + "/settings.json", t.data(), t.size()); }
void setLang(Lang l) { g_lang = l; settingsSave(); if (A.T) boneNames(*A.T); A.listDirty = true; }
static void setLayoutPref(int p) { A.layoutPref = p; settingsSave(); }

// ---------------------------------------------------------------- template / model / placement
bool loadTemplate(int id) {
  TemplateData d; std::string err;
  if (!A.db.loadTemplate(id, d, err)) { A.toast(T("Template not found: {name}", { {"name", std::to_string(id)} }), true); return false; }
  if (A.tplId != id && A.hasAnim && !A.motion) { A.animationName.clear(); A.hasAnim = false; A.playing = false; }
  A.T = std::make_unique<Template>(templateFrom(d, shownName(d.row))); A.tplId = id;
  for (size_t g = 0; g < A.db.groups.size(); g++) if (A.db.groups[g].id == d.row.grp) A.groupIdx = (int)g;
  if (A.motion && !A.T->suggested.empty() && !A.T->suggested.count(A.motion->id)) { A.motion = nullptr; A.animationName.clear(); A.hasAnim = false; }
  A.listDirty = true;
  return true;
}
static void uploadMeshes() {
  for (auto& m : A.meshes) m.release(); A.meshes.clear();
  for (auto& p : A.placed.parts) { A.meshes.emplace_back(); A.meshes.back().upload(p); }
}
void frameModel(bool front) {
  if (!A.hasModel && !A.T) return;
  Bounds b = A.hasModel ? A.tb : bounds(A.T->joints);
  // a playing motion lifts the body by its root height (posY): frame what is shown
  if (A.rigged && A.hasAnim && !A.anim.frames.empty() && !wpMainShowsBind()) { float y = A.anim.frames[std::min<size_t>(A.frame, A.anim.frames.size() - 1)].posY; b.center.y += y; }
  A.cam.frame(toView(b.center), std::max(0.2f, len(b.size)));
  if (front) A.cam.lookAxis(2, false);
}
void doPlace() {
  if (!A.hasModel) return;
  A.placed = placeParts(A.imported.parts, A.T.get(), A.place);
  A.tb = bounds(A.placed.parts);
  A.faceInfo = A.placed.flipped ? T("Turned 180° automatically: the model faced away (toes pointing away from the camera).") : "";
  uploadMeshes();
  A.rigged = false; A.hasAnim = false; A.motion = nullptr; A.animationName.clear(); A.markers.clear(); A.sel.clear(); A.joints.clear(); wpReset();
  if (A.T && A.T->hasHuman) { A.stage = Stage::Markers; A.active = HUMAN_MARKERS[0].id; }
  else if (A.T) { A.stage = Stage::Joints; A.joints = centreDepth(fitBox(*A.T, A.tb), depthProbe(A.placed.parts)); A.autoJoints = A.joints; }
  else A.stage = Stage::Empty;
}
bool openModel(int index) {
  if (index < 0 || index >= (int)A.files.models.size()) return false;
  std::string err;
  if (!loadModel(A.files, *A.files.models[index], A.imported, err)) { A.toast(err, true); return false; }
  A.modelIndex = index; A.hasModel = true;
  auto& s = A.imported.stats;
  A.modelInfo = T("{v} vertices, {f} triangles, {p} parts, {t} textures", { {"v", fmtNum((double)s.nv)}, {"f", fmtNum((double)s.nf)}, {"p", std::to_string(A.imported.parts.size())}, {"t", std::to_string(s.textures)} });
  if (!s.missing.empty()) { A.modelInfo += "\n"; A.modelInfo += T("Not found: "); for (size_t i = 0; i < s.missing.size(); i++) A.modelInfo += (i ? ", " : "") + s.missing[i]; }
  A.place = Place{};
  if (!A.T) { for (auto& t : A.db.templates) if (t.grp == "human") { loadTemplate(t.id); break; } }
  doPlace(); frameModel(true);
  return true;
}
bool openFiles(const std::vector<std::string>& paths) {
  std::string err;
  if (!collectFiles(paths, A.files, err) || A.files.models.empty()) { A.toast(err.empty() ? T("No model (.fbx .obj .glb .gltf) in the selected files") : err, true); return false; }
  return openModel(0);
}
void appDrop(const std::vector<std::string>& paths) { openFiles(paths); }

// ---------------------------------------------------------------- markers
static const MarkerDef* markerDef(const std::string& id) { for (auto* list : { &HUMAN_MARKERS, &HUMAN_EXTRA }) for (auto& m : *list) if (id == m.id) return &m; return nullptr; }
static V3 mirX(V3 q) { return { 2 * A.tb.center.x - q.x, q.y, q.z }; }
static void setMarker(const std::string& id, V3 p) {
  A.markers[id] = p; const MarkerDef* m = markerDef(id);
  if (A.symmetry && m && m->mirror) A.markers[m->mirror] = mirX(p);
}
static void guess() {
  if (A.stage != Stage::Markers || !A.hasModel) return;
  Markers g = guessMarkers(A.placed.parts, A.tb);
  DepthProbe probe = depthProbe(A.placed.parts);
  for (auto& [k, p] : g) p.z = probe(p.x, p.y, p.z);
  if (g.count("kneeL") && g.count("kneeR")) g["groin"].z = (g["kneeL"].z + g["kneeR"].z) / 2;
  A.markers = g; A.active.clear(); A.hideMarkers = false;
  A.toast(T("Markers estimated — check them and drag if needed"));
}
// the skeleton the current markers make (markers stage)
static std::vector<V3> previewJoints() {
  if (A.stage != Stage::Markers || !A.T || !A.T->hasHuman) return {};
  int n = 0; for (auto& m : HUMAN_MARKERS) n += A.markers.count(m.id); if (n < 5) return {};
  std::string err; return fitHuman(*A.T, A.markers, A.tb, nullptr, err);
}

// ---------------------------------------------------------------- picking (data space)
static bool pickModel(float sx, float sy, V3& out) {
  V3 o, d; A.cam.ray(sx, sy, o, d); o = fromView(o); d = fromView(d);
  std::vector<float> hits;
  for (auto& p : A.placed.parts) for (size_t t = 0; t + 2 < p.index.size(); t += 3) {
    V3 a = p.pos[p.index[t]], b = p.pos[p.index[t + 1]], c = p.pos[p.index[t + 2]], e1 = b - a, e2 = c - a, h = cross(d, e2); float det = dot(e1, h);
    if (std::fabs(det) < 1e-12f) continue; float f = 1 / det; V3 s = o - a; float u = f * dot(s, h); if (u < 0 || u > 1) continue;
    V3 q = cross(s, e1); float v = f * dot(d, q); if (v < 0 || u + v > 1) continue; float tt = f * dot(e2, q); if (tt > 1e-6f) hits.push_back(tt);
  }
  if (hits.empty()) {   // a gap: the plane through the model centre, facing the camera
    V3 n = norm(fromView(A.cam.target - A.cam.eye())); float den = dot(d, n); if (std::fabs(den) < 1e-9f) return false;
    float tt = dot(A.tb.center - o, n) / den; out = o + d * tt; return true;
  }
  std::sort(hits.begin(), hits.end()); V3 a = o + d * hits[0], b = hits.size() > 1 ? o + d * hits[1] : a;
  if (len(b - a) > 0.3f * (A.tb.size.y ? A.tb.size.y : 1)) b = a;
  out = (a + b) * 0.5f; return true;
}
static bool screenOf(V3 dataP, float& sx, float& sy) { return A.cam.project(toView(dataP), sx, sy); }

// ---------------------------------------------------------------- rig (background thread)
static void setBusy(const std::string& label) { std::lock_guard<std::mutex> l(A.mu); A.busyLabel = label; A.busyStep.clear(); A.busyT0 = A.now(); A.busy = true; }
static void step(const std::string& s) { std::lock_guard<std::mutex> l(A.mu); A.busyStep = s; }
void startAutoRig() {
  if (A.busy || !A.hasModel || !A.T) return;
  std::vector<V3> joints = A.joints; Stage stage = A.stage; Markers markers = A.markers;
  if (stage == Stage::Markers && A.T->hasHuman) {
    int missing = 0; std::string names; for (auto& m : HUMAN_MARKERS) if (!markers.count(m.id)) { missing++; names += (names.empty() ? "" : ", ") + std::string(T(m.label)); }
    if (missing > 3) { A.toast(std::string(T("Place the markers: ")) + names, true); return; }
  }
  if (A.worker.joinable()) A.worker.join();
  setBusy("Auto-Rig");
  const Template* T = A.T.get(); const std::vector<Part>* parts = &A.placed.parts; Bounds tb = A.tb; bool soft = A.soft; int smooth = A.smooth;
  A.worker = std::thread([=]() {
    RigResult r; auto t0 = std::chrono::steady_clock::now();
    step(::T("fitting the skeleton"));
    if (stage == Stage::Markers || joints.empty()) {
      DepthProbe probe = depthProbe(*parts);
      if (T->hasHuman) r.joints = fitHuman(*T, markers, tb, &probe, r.err); else r.joints = centreDepth(fitBox(*T, tb), probe);
    } else r.joints = joints;
    if (r.err.empty()) {
      r.fit = fitBind(*T, r.joints);
      const float scale = tb.size.y / (T->size.y ? T->size.y : 1);
      step(::T("assigning vertices to bones")); r.slots = skinSlots(*T, r.fit, *parts, smooth, scale);
      if (soft) { step(::T("smoothing the joints")); r.weights = skinWeights(*T, r.fit, *parts, r.slots, scale); } else r.weights = rigidWeights(r.slots);
      r.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    std::lock_guard<std::mutex> l(A.mu); A.rigDone = std::move(r);
  });
}
void finishRig(RigResult& r) {
  A.busy = false; if (A.worker.joinable()) A.worker.join();
  if (!r.err.empty()) { A.toast("Auto-Rig: " + r.err, true); return; }
  A.joints = r.joints; A.autoJoints = r.joints; A.fit = std::move(r.fit); A.slots = std::move(r.slots); A.weights = std::move(r.weights);
  A.bindInv.clear(); for (auto& M : A.fit.pal) A.bindInv.push_back(invert(M));
  for (size_t i = 0; i < A.meshes.size(); i++) A.meshes[i].uploadSkin(A.weights[i].b, A.weights[i].w);
  A.rigged = true; A.stage = Stage::Rigged; A.motion = nullptr; A.animationName.clear(); A.hasAnim = false; A.playing = false; A.rigId++; wpReset(); boneColoursRefresh();
  if (A.touch) frameModel(false);   // phones: the rigged model in its rest pose, framed (no empty view after the rig)
  A.toast(T("Rig done in {ms} ms: {p} parts, {b} bones", { {"ms", fmtNum(r.ms)}, {"p", std::to_string(A.meshes.size())}, {"b", std::to_string(A.T->skel.a.size())} }));
}

// ---------------------------------------------------------------- motions
bool playMotion(const MotionRow& m) {
  std::string err; Anim a;
  if (!A.db.loadMotion(m, a, err)) { A.toast(err, true); return false; }
  const bool fromRest = !A.hasAnim;
  A.anim = std::move(a); A.hasAnim = true; A.motion = &m; A.animationName = motionLabel(m); A.fps = 55; A.frame = 0; A.frameAcc = 0; A.playing = true;
  if (A.touch && fromRest) frameModel(false);   // phones: from the rest pose the body rises by the root height: keep it in view
  return true;
}
bool playCapoeira() {
  if (!A.rigged || !A.T) { A.toast(T("Rig the character before playing Capoeira"), true); return false; }
  std::vector<u8> data; std::string err;
  if (!platReadAsset("animations/Capoeira (1).fbx", data, err)) { A.toast(err, true); return false; }
  Anim animation;
  if (!importFbxAnimation(data.data(), data.size(), *A.T, A.fit, animation, err)) { A.toast(err, true); return false; }
  const bool fromRest = !A.hasAnim;
  A.anim = std::move(animation); A.hasAnim = true; A.motion = nullptr; A.animationName = "Capoeira";
  A.fps = 30; A.frame = 0; A.frameAcc = 0; A.playing = true;
  if (A.touch && fromRest) frameModel(false);
  return true;
}
void restPose() { A.motion = nullptr; A.animationName.clear(); A.hasAnim = false; A.playing = false; if (A.touch) frameModel(false); }   // touch: the rest pose stands lower (template floor): frame it
// the Rig test buttons: a database can name its everyday motions (meta "everyday": {"walk": [ids], ...}, the clean
// database does); else the built-in list of the original database. Motions of the current template come first.
static void testMotion(const char* key, const int* ids, size_t n) {
  std::vector<const MotionRow*> list;
  std::vector<int> own;
  auto ev = A.db.meta.find("everyday");
  if (ev != A.db.meta.end()) { Json j = parseJson(ev->second); for (auto& v : j[key].a) own.push_back((int)v.num()); }
  if (!own.empty()) {
    for (int pass = 0; pass < 2; pass++) for (int id : own) if (const MotionRow* m = A.db.motionById(id)) { const bool mine = m->owner == A.tplId; if (mine == (pass == 0)) list.push_back(m); }
  } else if (A.T && A.T->hasHuman) for (size_t i = 0; i < n; i++) if (const MotionRow* m = A.db.motionById(ids[i])) list.push_back(m);
  if (list.empty()) { A.toast(T("No such motion for this template"), true); return; }
  auto ti = A.testIdx.find(key); int& i = ti == A.testIdx.end() ? (A.testIdx[key] = -1) : ti->second;   // the first press plays the first one
  i = (i + 1) % (int)list.size(); if (i < 0) i = 0;
  playMotion(*list[i]);
}
static void rebuildList() {
  A.list.clear(); std::string q = lower(A.search); std::vector<std::string> words; { std::string w; for (char c : q + " ") { if (c == ' ') { if (!w.empty()) words.push_back(w); w.clear(); } else w += c; } }
  static const std::map<std::string, int> KR = { {"pose", 0}, {"move", 1}, {"emote", 2}, {"other", 3}, {"react", 4}, {"skill", 5}, {"attack", 6} };
  for (auto& m : A.db.motions) {
    if (A.onlyTemplate && A.T && !A.T->suggested.empty() && !A.T->suggested.count(m.id)) continue;
    if (!A.kinds.empty() && !A.kinds.count(m.kind)) continue;
    bool ok = true; for (auto& w : words) if (m.search.find(w) == std::string::npos) { ok = false; break; } if (!ok) continue;
    A.list.push_back(&m);
  }
  std::stable_sort(A.list.begin(), A.list.end(), [](const MotionRow* a, const MotionRow* b) { auto ka = KR.count(a->kind) ? KR.at(a->kind) : 3, kb = KR.count(b->kind) ? KR.at(b->kind) : 3; return ka < kb; });
  A.listDirty = false;
}

// ---------------------------------------------------------------- per-frame pose
std::vector<M4> skinOf(const std::vector<M4>& pal) { std::vector<M4> s(pal.size()); for (size_t k = 0; k < pal.size() && k < A.bindInv.size(); k++) s[k] = mul(A.bindInv[k], pal[k]); return s; }
std::vector<M4> currentPalette() {
  if (!A.rigged) return {};
  if (!A.hasAnim || A.anim.frames.empty()) return A.fit.pal;
  const Frame& f = A.anim.frames[std::min<size_t>(A.frame, A.anim.frames.size() - 1)];
  return buildPalette(A.fit.skel, f.mats.data(), f.mats.size(), translation(0, f.posY, 0));
}
static void tick(double dt) {
  if (A.hasAnim && A.playing && !A.anim.frames.empty()) { A.frameAcc += dt * A.fps; int n = (int)A.frameAcc; if (n) { A.frameAcc -= n; A.frame = (A.frame + n) % (int)A.anim.frames.size(); } }
}

// ---------------------------------------------------------------- navigation gizmo (Blender-like, top right of the view)
// click an axis ball: look along it (orthographic until you orbit away); drag the gizmo: orbit; numpad 1 / 3 / 7 (Ctrl = opposite), 5 = ortho
static const V3 NAV_V[6] = { {1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1} };
static float g_viewTop = 0;   // screen y of the 3D view area below the tool row
// orbiting with a finger: slower than with a mouse (independent of the screen density), smoothed, and it glides on
// for a moment after the finger is lifted
static float g_ivx = 0, g_ivy = 0; static Camera* g_icam = nullptr;
static void touchOrbit(Camera& c, float dx, float dy) {
  if (!A.touch) { c.orbit(dx, dy); return; }
  const float k = 1.1f / std::max(1.f, A.ui);   // a swipe across a phone screen turns the view about 180 degrees
  g_ivx = g_ivx * 0.35f + dx * k * 0.65f; g_ivy = g_ivy * 0.35f + dy * k * 0.65f;
  c.orbit(g_ivx, g_ivy); g_icam = &c;
}
static void orbitInertia() {
  if (!A.touch || !g_icam) return;
  if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || A.gesture.active) { g_icam = nullptr; g_ivx = g_ivy = 0; return; }   // a new touch stops it
  if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) return;
  if (std::fabs(g_ivx) + std::fabs(g_ivy) < 0.05f) { g_icam = nullptr; return; }
  g_icam->orbit(g_ivx, g_ivy); g_ivx *= 0.88f; g_ivy *= 0.88f;
}
static void settingsSave();
static float navR() { return px(A.layout == 1 || A.layout == 2 ? 34.f : 44.f); }
static void navCenter(float& cx, float& cy) { cx = A.vx + A.vw - navR() - px(18); cy = g_viewTop + navR() + px(18); }
static void navBall(int i, float& x, float& y, float& depth) {
  float cx, cy; navCenter(cx, cy); V3 e = A.cam.eye(), f = norm(A.cam.target - e), s = norm(cross(f, { 0, 1, 0 })); if (len(s) < 1e-4f) s = { 1, 0, 0 }; V3 u = cross(s, f);
  x = cx + dot(NAV_V[i], s) * navR(); y = cy - dot(NAV_V[i], u) * navR(); depth = -dot(NAV_V[i], f);
}
static void navSnap(int i) { A.cam.lookAxis(i / 2, i % 2 == 1); if (!A.cam.ortho) { A.cam.ortho = true; A.autoOrtho = true; } }
static void drawNav() {
  ImDrawList* dl = ImGui::GetBackgroundDrawList(); float cx, cy; navCenter(cx, cy);   // (behind panels, menus and popups)
  const bool small = A.layout == 1 || A.layout == 2; const float bR = px(small ? 8.f : 9.f), nR = px(small ? 6.f : 7.f);
  if (A.navHover >= 0 || A.navDrag || A.touch) dl->AddCircleFilled(ImVec2(cx, cy), navR() + px(12), IM_COL32(255, 255, 255, A.touch && !A.navDrag ? 18 : 28));
  static const ImU32 COL[3] = { IM_COL32(229, 72, 77, 255), IM_COL32(127, 186, 60, 255), IM_COL32(61, 143, 224, 255) }; static const char* LAB[3] = { "X", "Y", "Z" };
  int order[6] = { 0, 1, 2, 3, 4, 5 }; float x[6], y[6], d[6]; for (int i = 0; i < 6; i++) navBall(i, x[i], y[i], d[i]);
  std::sort(order, order + 6, [&](int a, int b) { return d[a] < d[b]; });
  for (int k = 0; k < 6; k++) {
    int i = order[k]; ImU32 c = COL[i / 2]; bool pos = i % 2 == 0;
    if (pos) dl->AddLine(ImVec2(cx, cy), ImVec2(x[i], y[i]), c, px(2));
    if (pos) dl->AddCircleFilled(ImVec2(x[i], y[i]), bR, c); else { dl->AddCircleFilled(ImVec2(x[i], y[i]), nR, (c & 0x00ffffff) | 0x55000000); dl->AddCircle(ImVec2(x[i], y[i]), nR, c, 0, px(1.5f)); }
    if (A.navHover == i) dl->AddCircle(ImVec2(x[i], y[i]), pos ? bR : nR, IM_COL32_WHITE, 0, px(2));
    if (pos) { ImVec2 ts = ImGui::CalcTextSize(LAB[i / 2]); dl->AddText(ImVec2(x[i] - ts.x / 2, y[i] - ts.y / 2), IM_COL32(0, 0, 0, 255), LAB[i / 2]); }
  }
  // the mode switch under the gizmo: XYZ (a tap on a ball = straight view) or Free (turns only, smoothly)
  const char* ml = A.navFree ? L("Free") : "XYZ"; const ImVec2 ts = ImGui::CalcTextSize(ml); const float by = cy + navR() + px(24);
  dl->AddRectFilled(ImVec2(cx - ts.x / 2 - px(10), by - ts.y / 2 - px(5)), ImVec2(cx + ts.x / 2 + px(10), by + ts.y / 2 + px(5)), A.navFree ? IM_COL32(41, 98, 176, 230) : IM_COL32(32, 39, 49, 230), px(10));
  dl->AddText(ImVec2(cx - ts.x / 2, by - ts.y / 2), IM_COL32(236, 240, 245, 255), ml);
}
static bool navModeHit(float sx, float sy) { float cx, cy; navCenter(cx, cy); const float by = cy + navR() + px(24); return std::fabs(sx - cx) < px(40) && std::fabs(sy - by) < px(18); }
static bool navInput(float sx, float sy) {   // screen coordinates
  float cx, cy; navCenter(cx, cy); ImGuiIO& io = ImGui::GetIO();
  const float thr = io.MouseDragThreshold;
  if (A.navDrag) {   // a drag turns the view; in XYZ mode a tap (no drag) on a ball gives the straight view
    const bool moved = io.MouseDragMaxDistanceSqr[0] > thr * thr;
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) { if (moved) { ImVec2 d = io.MouseDelta; touchOrbit(A.cam, d.x, d.y); } }
    else { if (!A.navFree && A.navPress >= 0 && !moved) navSnap(A.navPress); A.navDrag = false; A.navPress = -1; }
    return true;
  }
  A.navHover = -1;
  if (navModeHit(sx, sy)) { if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { A.navFree = !A.navFree; settingsSave(); } return true; }
  if (std::hypot(sx - cx, sy - cy) > navR() + px(14)) return false;
  const float hit = px(A.touch ? 16.f : 11.f); float best = hit, x, y, d, bd = -2; for (int i = 0; i < 6; i++) { navBall(i, x, y, d); float r = std::hypot(sx - x, sy - y); if (r < best || (r < hit && d > bd)) { if (r < hit) { best = r; bd = d; A.navHover = i; } } }
  if (A.navFree) A.navHover = -1;   // Free: the balls do not react
  if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { A.navDrag = true; A.navPress = A.navHover; }
  return true;
}
static void navKeys() {
  if (ImGui::GetIO().WantTextInput) return; ImGuiIO& io = ImGui::GetIO();
  if (ImGui::IsKeyPressed(ImGuiKey_Keypad1)) navSnap(io.KeyCtrl ? 5 : 4);
  if (ImGui::IsKeyPressed(ImGuiKey_Keypad3)) navSnap(io.KeyCtrl ? 1 : 0);
  if (ImGui::IsKeyPressed(ImGuiKey_Keypad7)) navSnap(io.KeyCtrl ? 3 : 2);
  if (ImGui::IsKeyPressed(ImGuiKey_Keypad5)) { A.cam.ortho = !A.cam.ortho; A.autoOrtho = false; }
  if (A.autoOrtho && A.cam.ortho && A.cam.alignedAxis() < 0) { A.cam.ortho = false; A.autoOrtho = false; }   // orbiting away brings the perspective back
}

// ---------------------------------------------------------------- move gizmo (✥ Move): arrows X / Y / Z, straight like Blender
//   markers stage: the model and its markers move together; joints stage: the selected joints move (with their mirror
//   partners when Symmetry is on), or the model when no joint is selected
static V3 moveCenter() {
  if (A.stage == Stage::Joints && !A.sel.empty()) { V3 c{}; for (int i : A.sel) c = c + A.joints[i]; return c / (float)A.sel.size(); }
  return A.tb.center;
}
static bool moveActive() { return A.moveTool && A.hasModel && A.tab == 0 && (A.stage == Stage::Markers || A.stage == Stage::Joints); }
static float pxWorld(V3 c) { return 2 * len(A.cam.eye() - c) * std::tan(A.cam.fov * 3.14159265f / 360) / std::max(1, A.cam.h) / (A.cam.ortho ? A.cam.zoom : 1.f); }
static V3 axisView(int k) { return k == 0 ? V3{ 1, 0, 0 } : k == 1 ? V3{ 0, 1, 0 } : V3{ 0, 0, 1 }; }
static void shiftModel(V3 d) {   // d in data space
  for (auto& p : A.placed.parts) for (auto& v : p.pos) v = v + d;
  A.place.hasOffset = true; A.place.offset = A.place.offset + d; A.tb = bounds(A.placed.parts);
  if (A.stage == Stage::Markers) for (auto& [k, m] : A.markers) m = m + d;
  for (size_t i = 0; i < A.meshes.size(); i++) A.meshes[i].updatePositions(A.placed.parts[i].pos);
}
static void resetPosition() { if (A.place.hasOffset) { V3 o = A.place.offset; shiftModel(o * -1.f); } A.place.hasOffset = false; A.place.offset = {}; }
static void moveDraw(std::vector<LineVert>& lines) {
  if (!moveActive()) return;
  V3 c = toView(moveCenter()); float k = pxWorld(c);
  static const u32 COL[3] = { 0xe5484d, 0x7fba3c, 0x3d8fe0 };
  for (int a = 0; a < 3; a++) {
    V3 tip = c + axisView(a) * (px(85) * k); u32 col = A.moveAxis == a || (A.moveAxis < 0 && A.moveHover == a) ? abgr(0xffd34d) : abgr(COL[a]);
    auto L = [&](V3 p, V3 q) { lines.push_back({ p.x, p.y, p.z, col }); lines.push_back({ q.x, q.y, q.z, col }); };
    L(c, tip); V3 o1 = axisView((a + 1) % 3) * (px(6) * k), o2 = axisView((a + 2) % 3) * (px(6) * k), back = axisView(a) * (-px(14) * k);
    L(tip, tip + back + o1); L(tip, tip + back - o1); L(tip, tip + back + o2); L(tip, tip + back - o2);
  }
}
static bool moveInput(float mx, float my) {
  if (!moveActive()) return false;
  V3 c = toView(moveCenter()); float k = pxWorld(c), cx, cy; if (!A.cam.project(c, cx, cy)) return false;
  if (A.moveAxis >= 0) {
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      V3 ax = axisView(A.moveAxis); float tx, ty; A.cam.project(c + ax * (px(85) * k), tx, ty);
      float vx = tx - cx, vy = ty - cy, l = std::hypot(vx, vy); if (l < 1) return true;
      float along = ((mx - A.moveLastX) * vx + (my - A.moveLastY) * vy) / l, world = along / l * px(85) * k;
      A.moveLastX = mx; A.moveLastY = my;
      V3 dv = ax * world, dd = fromView(dv);   // view -> data (Z mirrored)
      if (A.stage == Stage::Joints && !A.sel.empty()) { for (int i : A.sel) { A.joints[i] = A.joints[i] + dd; int m = A.T->mirror[i]; if (A.symmetry && m >= 0 && !A.sel.count(m)) A.joints[m] = mirX(A.joints[i]); } }
      else shiftModel(dd);
    } else A.moveAxis = -1;
    return true;
  }
  A.moveHover = -1;
  for (int a = 0; a < 3; a++) { float tx, ty; if (!A.cam.project(c + axisView(a) * (px(85) * k), tx, ty)) continue; float vx = tx - cx, vy = ty - cy, l2 = vx * vx + vy * vy; float t = l2 > 0 ? clampf(((mx - cx) * vx + (my - cy) * vy) / l2, 0.1f, 1) : 0; if (std::hypot(cx + vx * t - mx, cy + vy * t - my) < px(A.touch ? 18.f : 8.f)) A.moveHover = a; }
  if (A.moveHover >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { A.moveAxis = A.moveHover; A.moveLastX = mx; A.moveLastY = my; return true; }
  return false;
}

// ---------------------------------------------------------------- 3D view
static void drawScene(float s = 1) {   // s: the picture scale (touch screens draw at half size while the view moves)
  Renderer& R = A.R; R.beginFrame((int)(A.vx * s), (int)(A.vy * s), (int)(A.vw * s), (int)(A.vh * s), A.cam);
  if (!(A.tab == 0 && (wpActive() || wpMainShowsBind()))) R.drawGrid(4, 40);   // weight paint / T-pose: no floor grid over the model (the bind pose stands around the floor plane)
  std::vector<M4> pal = A.tab == 1 && acReady() ? acPalette() : A.rigged && wpMainShowsBind() ? A.fit.pal : currentPalette(), skin;
  if (A.rigged) skin = skinOf(pal);
  const bool heat = A.tab == 0 && A.rigged && (wpActive() || A.boneColours);
  for (auto& m : A.meshes) R.drawMesh(m, A.rigged ? &skin : nullptr, heat);
  std::vector<LineVert> lines, pts;
  auto L2 = [&](V3 a, V3 b, u32 c) { V3 va = toView(a), vb = toView(b); lines.push_back({ va.x, va.y, va.z, c }); lines.push_back({ vb.x, vb.y, vb.z, c }); };
  auto P1 = [&](V3 a, u32 c) { V3 v = toView(a); pts.push_back({ v.x, v.y, v.z, c }); };
  auto skeleton = [&](const std::vector<V3>& J, u32 lc, u32 pc) { for (size_t i = 0; i < J.size(); i++) { int a = A.T->ofP[i], par = a >= 0 ? A.T->ofA[a] : -1; if (par >= 0) L2(J[par], J[i], lc); P1(J[i], pc); } };
  if (A.T && !A.hasModel && A.ghost) skeleton(A.T->joints, abgr(0x9fd4ff, 200), abgr(0x9fd4ff));
  if (A.stage == Stage::Markers) {
    if (A.showBones) { auto J = previewJoints(); if (!J.empty()) skeleton(J, abgr(0x9fd4ff, 230), abgr(0x9fd4ff)); }
    R.drawLines(lines, true, 1.5f); R.drawPoints(pts, true, 7); lines.clear(); pts.clear();
    if (!A.hideMarkers) for (auto& m : HUMAN_MARKERS) { auto it = A.markers.find(m.id); if (it != A.markers.end()) P1(it->second, A.active == m.id ? 0xffffffffu : abgr(m.color)); }
    if (!A.hideMarkers) for (auto& m : HUMAN_EXTRA) { auto it = A.markers.find(m.id); if (it != A.markers.end()) P1(it->second, abgr(m.color)); }
    R.drawPoints(pts, true, 13); pts.clear();
  } else if (A.stage == Stage::Joints) {
    for (size_t i = 0; i < A.joints.size(); i++) { int a = A.T->ofP[i], par = a >= 0 ? A.T->ofA[a] : -1; if (par >= 0) L2(A.joints[par], A.joints[i], abgr(0xffcc33, 220)); P1(A.joints[i], A.sel.count((int)i) ? abgr(0x33ffee) : abgr(0xff9a3c)); }
    R.drawLines(lines, true, 1.5f); R.drawPoints(pts, true, 12); lines.clear(); pts.clear();
  } else if (A.tab == 1) {
    acDrawOverlay(lines, pts); R.drawLines(lines, true, 1.5f); R.drawPoints(pts, true, 11); lines.clear(); pts.clear();
  } else if (A.stage == Stage::Rigged && A.showBones) {
    const int nP = (int)A.fit.skel.p.size();
    for (int i = 0; i < nP; i++) for (int c : childList(A.fit.skel.p[i].child)) if (nP + c < (int)pal.size()) L2(transOf(pal[i]), transOf(pal[nP + c]), abgr(0xffcc33, 230));
    for (size_t j = 0; j < A.fit.skel.a.size(); j++) for (int c : childList(A.fit.skel.a[j].child)) if (c < nP) L2(transOf(pal[nP + j]), transOf(pal[c]), abgr(0xffcc33, 230));
    for (auto& M : pal) P1(transOf(M), abgr(0xff5533));
    R.drawLines(lines, true, 1.5f); R.drawPoints(pts, true, 6); lines.clear(); pts.clear();
  }
  if (A.stage == Stage::Rigged && A.tab == 0) wpDrawOverlay(lines);
  R.drawLines(lines, true); R.drawPoints(pts, true); lines.clear(); pts.clear();
  moveDraw(lines);
  if (!lines.empty()) { R.drawLines(lines, true, 3.5f); pts.push_back({ lines[0].x, lines[0].y, lines[0].z, 0xffffffffu }); R.drawPoints(pts, true, 9); }
}
static bool g_gestureInView = false, g_gestureIn2 = false, g_cancelPress = false;
static void viewportInput() {
  ImGuiIO& io = ImGui::GetIO();
  orbitInertia();
  // two fingers (touch screens): pinch = zoom, drag = pan, twist = turn. They never paint, place or drag anything.
  if (A.gesture.active) {
    const Gesture& g = A.gesture;
    if (g.started) {
      const float top = io.DisplaySize.y - A.vy - A.vh, H = io.DisplaySize.y;
      g_gestureInView = g.cx > A.vx && g.cx < A.vx + A.vw && g.cy > top && g.cy < top + A.vh;
      g_gestureIn2 = A.wp.rw > 0 && g.cx > A.wp.rx && g.cx < A.wp.rx + A.wp.rw && H - g.cy > A.wp.ry && H - g.cy < A.wp.ry + A.wp.rh;
      g_cancelPress = true; A.dragging = false; A.navDrag = false; A.moveAxis = -1; wpCancelRecentStroke();
    }
    Camera* cam = g_gestureIn2 ? &A.wp.cam2 : g_gestureInView ? &A.cam : nullptr;
    if (cam) { if (g.zoom > 0 && g.zoom != 1) cam->dolly(1 / g.zoom); if (g.dx || g.dy) cam->pan(g.dx, g.dy); if (g.twist) cam->orbit(-g.twist / 0.008f, 0); }
    return;
  }
  if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) g_cancelPress = false;
  if (!A.vpHover && !A.navDrag && A.moveAxis < 0 && !A.wp.painting && !A.dragging) { A.wp.hasHit = false; A.navHover = -1; return; }
  const float mx = io.MousePos.x - A.vx, my = io.MousePos.y - (io.DisplaySize.y - A.vy - A.vh);
  if (navInput(io.MousePos.x, io.MousePos.y)) return;
  if (moveInput(mx, my)) { if (io.MouseWheel != 0) A.cam.dolly(io.MouseWheel > 0 ? 0.9f : 1.1f); return; }
  if (A.tab == 1) {
    const bool used = acViewportInput(mx, my);
    if (io.MouseWheel != 0) A.cam.dolly(io.MouseWheel > 0 ? 0.9f : 1.1f);
    if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0)) { ImVec2 d = io.MouseDelta; if (io.KeyShift) A.cam.pan(d.x, d.y); else A.cam.orbit(d.x, d.y); }
    if (!used && ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0)) { ImVec2 d = io.MouseDelta; A.cam.pan(d.x, d.y); }
    if (!used && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2)) { ImVec2 d = io.MouseDelta; touchOrbit(A.cam, d.x, d.y); }
    return;
  }
  if (wpViewportInput(mx, my)) { if (io.MouseWheel != 0) A.cam.dolly(io.MouseWheel > 0 ? 0.9f : 1.1f); if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0)) { ImVec2 d = io.MouseDelta; if (io.KeyShift) A.cam.pan(d.x, d.y); else A.cam.orbit(d.x, d.y); } return; }
  // Blender navigation: middle-drag orbits, Shift+middle pans, wheel zooms; left-drag on empty space orbits, right-drag pans
  if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0)) { ImVec2 d = io.MouseDelta; if (io.KeyShift) A.cam.pan(d.x, d.y); else A.cam.orbit(d.x, d.y); }
  if (ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0)) { ImVec2 d = io.MouseDelta; A.cam.pan(d.x, d.y); }
  if (io.MouseWheel != 0) A.cam.dolly(io.MouseWheel > 0 ? 0.9f : 1.1f);
  // markers / joints
  if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    A.dragging = false; float best = px(A.touch ? 26.f : 14.f);
    auto test = [&](V3 p, int kind, const std::string& id, int ji) { float sx, sy; if (!screenOf(p, sx, sy)) return; float d = std::hypot(sx - mx, sy - my); if (d < best) { best = d; A.drag = {}; A.drag.kind = kind; A.drag.marker = id; A.drag.start = p; if (ji >= 0) A.drag.from[ji] = p; A.dragging = true; } };
    if (A.stage == Stage::Markers && !A.hideMarkers) for (auto& [id, p] : A.markers) test(p, 1, id, -1);
    if (A.stage == Stage::Joints) for (size_t i = 0; i < A.joints.size(); i++) test(A.joints[i], 2, "", (int)i);
    if (A.dragging) { A.drag.planeP = A.drag.start; A.drag.planeN = norm(fromView(A.cam.target - A.cam.eye())); if (A.drag.kind == 2) { int i = A.drag.from.begin()->first; if (!io.KeyCtrl) A.sel = { i }; else A.sel.insert(i); } }
  }
  if (A.dragging && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2)) {
    V3 o, d; A.cam.ray(mx, my, o, d); o = fromView(o); d = fromView(d); float den = dot(d, A.drag.planeN);
    if (std::fabs(den) > 1e-9f) {
      V3 p = o + d * (dot(A.drag.planeP - o, A.drag.planeN) / den);
      if (A.drag.kind == 1) setMarker(A.drag.marker, p);
      else { V3 dd = p - A.drag.start; for (auto& [i, p0] : A.drag.from) { A.joints[i] = p0 + dd; int m = A.T->mirror[i]; if (A.symmetry && m >= 0 && !A.drag.from.count(m)) A.joints[m] = mirX(A.joints[i]); } }
    }
  } else if (!A.dragging && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2)) { ImVec2 d = io.MouseDelta; touchOrbit(A.cam, d.x, d.y); }
  if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
    const bool moved = io.MouseDragMaxDistanceSqr[0] > io.MouseDragThreshold * io.MouseDragThreshold * 0.45f;
    if (!A.dragging && !moved && !g_cancelPress && A.vpHover && A.stage == Stage::Markers && !A.active.empty() && !A.hideMarkers) {
      V3 p; if (pickModel(mx, my, p)) { setMarker(A.active, p); A.active.clear(); for (auto& m : HUMAN_MARKERS) if (!A.markers.count(m.id)) { A.active = m.id; break; } }
    }
    A.dragging = false;
  }
}

// ---------------------------------------------------------------- UI
static ImVec4 ACC(0.94f, 0.63f, 0.13f, 1);
bool Primary(const char* label, float w) {
  ImVec2 size(w, 0);
  ImGui::PushStyleColor(ImGuiCol_Button, ACC); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, 0.72f, 0.25f, 1)); ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.08f, 0.06f, 0.02f, 1));
  bool r = ImGui::Button(label, size); ImGui::PopStyleColor(3); return r;
}
void Hint(const std::string& s) { ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.6f, 0.68f, 1)); ImGui::TextWrapped("%s", s.c_str()); ImGui::PopStyleColor(); }
bool Toggle(const char* label, bool on) { if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.55f, 0.95f, 1)); bool r = ImGui::Button(label); if (on) ImGui::PopStyleColor(); return r; }

static void secModel() {
  {
    if (Primary(L("Choose files…"))) platOpen(FileKind::Model, true, [](const std::vector<std::string>& f) { if (!f.empty()) openFiles(f); });
    Hint(L("FBX, OBJ (+MTL), GLB/glTF, or a ZIP with the model and its textures (PNG/JPG/TGA/DDS are matched by name). You can also drag & drop onto the 3D view. Files are processed on this device."));
    if (A.files.models.size() > 1) {
      std::string cur = A.files.models[A.modelIndex]->path;
      if (ImGui::BeginCombo(L("Model"), cur.c_str())) { for (int i = 0; i < (int)A.files.models.size(); i++) if (ImGui::Selectable(A.files.models[i]->path.c_str(), i == A.modelIndex)) openModel(i); ImGui::EndCombo(); }
    }
    if (A.hasModel) { ImGui::TextWrapped("%s", A.imported.name.c_str()); Hint(A.modelInfo); if (A.imported.stats.nv > 40000) ImGui::TextColored(ImVec4(1, 0.75f, 0.3f, 1), "%s", L("Heavy model; animation playback may be slow.")); }
    else Hint(L("No model yet."));
    if (A.hasModel) {
      ImGui::TextUnformatted(L("Rotate")); ImGui::SameLine();
      auto rot = [&](const char* lab, float* v, float d, bool y) { Flow(lab); if (ImGui::SmallButton(lab)) { if (y && A.placed.flipped) A.place.rotY += 180; if (y) A.place.autoFace = false; *v = std::fmod(*v + d + 360, 360); doPlace(); } };
      rot("Y 180", &A.place.rotY, 180, true); rot("Y+90", &A.place.rotY, 90, true); rot("Y-90", &A.place.rotY, -90, true); rot("X+90", &A.place.rotX, 90, false); rot("X-90", &A.place.rotX, -90, false);
      ImGui::TextUnformatted(L("Position")); if (A.layout != 1) { ImGui::SameLine(); if (ImGui::SmallButton(L("✥ Move"))) A.moveTool = true; } Flow(L("Reset position")); if (ImGui::SmallButton(L("Reset position"))) resetPosition();
      if (ImGui::Checkbox(L("Auto facing"), &A.place.autoFace)) doPlace();
      if (!A.faceInfo.empty()) Hint(A.faceInfo);
      if (ImGui::Checkbox(L("Auto scale"), &A.place.autoScale)) doPlace();
      if (!A.place.autoScale) { ImGui::SetNextItemWidth(px(120)); if (ImGui::InputFloat(L("Scale"), &A.place.scale, 0.01f, 0.1f, "%.4f")) { A.place.scale = std::max(1e-4f, A.place.scale); doPlace(); } }
    }
  }
}
static void secTemplate() {
  {
    if (!A.db.groups.empty()) {
      auto& g = A.db.groups[A.groupIdx];
      int count = 0; for (auto& t : A.db.templates) count += t.grp == g.id;
      std::string gl = (g_lang == Lang::ID ? g.labelId : g.label) + " (" + std::to_string(count) + ")";
      ImGui::SetNextItemWidth(-1);
      if (ImGui::BeginCombo("##grp", gl.c_str())) { for (int i = 0; i < (int)A.db.groups.size(); i++) { auto& gg = A.db.groups[i]; if (ImGui::Selectable((g_lang == Lang::ID ? gg.labelId : gg.label).c_str(), i == A.groupIdx)) A.groupIdx = i; } ImGui::EndCombo(); }
      const TemplateRow* curT = A.db.templateById(A.tplId);
      ImGui::SetNextItemWidth(-1);
      if (ImGui::BeginCombo("##tpl", curT ? shownName(*curT).c_str() : "")) {
        ImGui::InputTextWithHint("##tf", L("search"), A.tplFilter, sizeof A.tplFilter);
        std::string f = lower(A.tplFilter);
        for (auto& t : A.db.templates) {
          if (t.grp != g.id) continue; std::string nm = shownName(t); if (!f.empty() && lower(nm + " " + t.name).find(f) == std::string::npos) continue;
          if (ImGui::Selectable(nm.c_str(), t.id == A.tplId)) { loadTemplate(t.id); doPlace(); }
        }
        ImGui::EndCombo();
      }
    }
    ImGui::Checkbox(L("Ghost"), &A.ghost);
    if (A.T) {
      Hint(T("{name}: {p} joints (P), {a} bones (A), height {h} units", { {"name", A.T->name}, {"p", std::to_string(A.T->skel.p.size())}, {"a", std::to_string(A.T->skel.a.size())}, {"h", strf("%.2f", A.T->size.y)} }));
      if (A.T->hasHuman) ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.45f, 1), "%s", L("Human skeleton recognised → marker mode (8 points).")); else ImGui::TextColored(ImVec4(1, 0.75f, 0.3f, 1), "%s", L("Non-human skeleton → joints are placed from the model size and can be moved."));
    }
  }
}
static int markersPlaced() { int n = 0; for (auto& m : HUMAN_MARKERS) n += A.markers.count(m.id); return n; }
static std::string markersTitle() {
  const int nm = markersPlaced();
  return A.stage == Stage::Markers ? strf("%s (%d/%d)###sec3", L("3. Markers"), nm, (int)HUMAN_MARKERS.size()) : A.stage == Stage::Rigged ? std::string(L("3. Markers / joints ✓")) + "###sec3" : std::string(L("3. Markers")) + "###sec3";
}
static bool markerChip(const MarkerDef& m, bool optional);
static void secMarkers() {
  {
    if (A.stage == Stage::Markers) {
      if (ImGui::Button(L("Reset markers"))) { A.markers.clear(); A.active = HUMAN_MARKERS[0].id; } Flow(L("Guess markers"));
      if (ImGui::Button(L("Guess markers"))) guess(); Flow(L("Hide"));
      if (ImGui::Button(A.hideMarkers ? L("Show") : L("Hide"))) A.hideMarkers = !A.hideMarkers;
      Hint(A.touch ? L("Tap the model in front view, in order. Points are placed in the middle of the body and can be dragged with a finger. Left/right = the model’s own sides (facing the camera, the model’s left is on the right of the screen).") : L("Click on the model in front view, in order. Points are placed in the middle of the body and can be dragged. Left/right = the model’s own sides (facing the camera, the model’s left is on the right of the screen)."));
      ImGui::Checkbox(L("Symmetry"), &A.symmetry);
      if (A.layout != 0) {
        bool first = true; for (auto& m : HUMAN_MARKERS) { if (!first) Flow(T(m.label), px(44)); first = false; markerChip(m, false); }
        Hint(L("Optional points — automatic (grey) until you drag or place them"));
        first = true; for (auto& m : HUMAN_EXTRA) { if (!first) Flow(T(m.label), px(44)); first = false; markerChip(m, true); }
        if (!A.active.empty() && A.markers.count(A.active)) { if (ImGui::Button((std::string("× ") + T("Remove") + ": " + T(markerDef(A.active)->label)).c_str())) A.markers.erase(A.active); }
      } else
      for (auto* list : { &HUMAN_MARKERS, &HUMAN_EXTRA }) {
        if (list == &HUMAN_EXTRA) Hint(L("Optional points — automatic (grey) until you drag or place them"));
        for (auto& m : *list) {
          bool has = A.markers.count(m.id), on = A.active == m.id;
          ImGui::PushID(m.id);
          ImVec4 c((m.color >> 16 & 255) / 255.f, (m.color >> 8 & 255) / 255.f, (m.color & 255) / 255.f, 1);
          ImGui::ColorButton("##c", has ? c : ImVec4(0.54f, 0.59f, 0.66f, 1), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoBorder, ImVec2(px(12), px(12))); ImGui::SameLine();
          std::string lab = std::string(T(m.label)) + (has ? "  ✓" : list == &HUMAN_EXTRA ? std::string("  · ") + T("auto") : "");
          if (ImGui::Selectable(lab.c_str(), on, 0, ImVec2(ImGui::GetContentRegionAvail().x - px(A.touch ? 40.f : 26.f), 0))) A.active = m.id;
          if (has) { ImGui::SameLine(); if (A.touch ? ImGui::Button("×", ImVec2(px(32), 0)) : ImGui::SmallButton("×")) { A.markers.erase(m.id); A.active = m.id; } }
          ImGui::PopID();
        }
      }
      if (!A.active.empty()) { const MarkerDef* d = markerDef(A.active); if (d) ImGui::TextColored(ImVec4(1, 0.75f, 0.3f, 1), "%s", T("Click the model for: {name}", { {"name", T(d->label)} }).c_str()); }
      else ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.45f, 1), "%s", L("All markers placed — press Auto-Rig."));
    } else if (A.stage == Stage::Joints) {
      Hint(L("Adjust the joints, then Auto-Rig")); ImGui::Checkbox(L("Symmetry"), &A.symmetry);
      if (ImGui::Button(L("Reset joints"))) A.joints = A.autoJoints;
    } else if (A.stage == Stage::Rigged) Hint(L("Rig done. Press \"Edit joints\" to correct the bone positions."));
    else Hint(L("Load a model and a template first."));
  }
}
static void secRig() {
  {
    ImGui::Checkbox(L("Smooth joints"), &A.soft); Hint(L("bend smoothly at elbows, knees, shoulders and hips (up to 4 bones per vertex)"));
    ImGui::SetNextItemWidth(px(A.touch ? 120.f : 80.f)); ImGui::InputInt(L("Smoothing"), &A.smooth); A.smooth = std::clamp(A.smooth, 0, 8);
    ImGui::BeginDisabled(!A.hasModel || !A.T || A.busy);
    if (Primary("Auto-Rig", px(120))) startAutoRig();
    ImGui::EndDisabled(); Flow(L("Edit joints"));
    ImGui::BeginDisabled(!A.rigged);
    if (ImGui::Button(L("Edit joints"))) { A.stage = Stage::Joints; A.rigged = false; A.hasAnim = false; wpReset(); for (auto& m : A.meshes) { m.hasSkin = false; m.dropColors(); } }
    ImGui::EndDisabled();
    if (A.rigged) {
      // counted again only after a rig or a weight edit (counting every frame cost ~10 ms on a phone with 537k vertices)
      static std::map<int, int> cnt; static int cntRig = -1, cntVer = -1;
      if (cntRig != A.rigId || cntVer != A.wp.ver) { cnt.clear(); for (auto& s : A.slots) for (u16 x : s) cnt[x]++; cntRig = A.rigId; cntVer = A.wp.ver; }
      Hint(L("Vertices per bone (Bone colours in the 3D view):"));
      const int nP = (int)A.T->skel.p.size();
      for (auto& [s, n] : cnt) { auto c = slotColor(s); ImGui::ColorButton("##b", ImVec4(c[0], c[1], c[2], 1), ImGuiColorEditFlags_NoTooltip, ImVec2(px(10), px(10))); ImGui::SameLine(); ImGui::Text("%s", (s >= nP ? A.T->namesA[s - nP] : A.T->namesP[s]).c_str()); ImGui::SameLine(ImGui::GetContentRegionAvail().x - px(40)); ImGui::TextDisabled("%s", fmtNum(n).c_str()); }
    }
  }
}
// a marker as a chip: its colour, the name, ✓ when placed; tap = place this one next
static bool markerChip(const MarkerDef& m, bool optional) {
  const bool has = A.markers.count(m.id), on = A.active == m.id;
  const ImVec4 c((m.color >> 16 & 255) / 255.f, (m.color >> 8 & 255) / 255.f, (m.color & 255) / 255.f, 1);
  std::string lab = std::string("● ") + T(m.label) + (has ? " ✓" : optional ? " ·" : "");
  ImGui::PushID(m.id);
  ImGui::PushStyleColor(ImGuiCol_Button, on ? ImVec4(0.2f, 0.55f, 0.95f, 1) : ImGui::GetStyle().Colors[ImGuiCol_Button]);
  ImGui::PushStyleColor(ImGuiCol_Text, has || on ? ImVec4(1, 1, 1, 1) : ImVec4(0.75f, 0.79f, 0.85f, 1));
  // the dot in the marker's colour: drawn over the "●" of the label
  const ImVec2 p = ImGui::GetCursorScreenPos(); const bool r = ImGui::Button(lab.c_str());
  const float fh = ImGui::GetFontSize(); ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + ImGui::GetStyle().FramePadding.x + fh * 0.36f, p.y + ImGui::GetStyle().FramePadding.y + fh * 0.55f), fh * 0.36f, has ? ImGui::ColorConvertFloat4ToU32(c) : IM_COL32(138, 150, 168, 255));
  ImGui::PopStyleColor(2); ImGui::PopID();
  if (r) A.active = m.id;
  return r;
}
static void leftPanel() {
  if (ImGui::CollapsingHeader(L("1. Model"), ImGuiTreeNodeFlags_DefaultOpen)) secModel();
  if (ImGui::CollapsingHeader(L("2. Skeleton template"), ImGuiTreeNodeFlags_DefaultOpen)) secTemplate();
  if (ImGui::CollapsingHeader(markersTitle().c_str(), ImGuiTreeNodeFlags_DefaultOpen)) secMarkers();
  if (ImGui::CollapsingHeader(L("4. Rig"), ImGuiTreeNodeFlags_DefaultOpen)) secRig();
  if (ImGui::CollapsingHeader(L("5. Bone influence"), ImGuiTreeNodeFlags_DefaultOpen)) wpPanel();
}
static bool motionCard(const MotionRow& m, float w, float h);
static void hScrollBegin(const char* id) { ImGui::BeginChild(id, ImVec2(0, ImGui::GetFrameHeight() + px(2)), 0, ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground); }
static void secMotion() {
  const bool phone = A.layout != 0;   // phones and tablets: chips and cards
  ImGui::TextUnformatted(L("Motion library")); ImGui::SameLine(); ImGui::TextDisabled("%s / %s", fmtNum((double)A.list.size()).c_str(), fmtNum((double)A.db.motions.size()).c_str());
  ImGui::SetNextItemWidth(-1); if (ImGui::InputTextWithHint("##q", L("search motions: idle, attack, jump…"), A.search, sizeof A.search)) A.listDirty = true;
  Hint(L("Rig test (everyday motions)"));
  if (phone) { hScrollBegin("##tests"); auto pill = [](const char* l) { bool r = Primary(l); ImGui::SameLine(); return r; };
    if (pill(L("■ Rest pose"))) restPose(); if (pill(L("Idle"))) testMotion("idle", EVERYDAY_IDLE, std::size(EVERYDAY_IDLE)); if (pill(L("Walk"))) testMotion("walk", EVERYDAY_WALK, std::size(EVERYDAY_WALK));
    if (pill(L("Run"))) testMotion("run", EVERYDAY_RUN, std::size(EVERYDAY_RUN)); if (pill(L("Jump"))) testMotion("jump", EVERYDAY_JUMP, std::size(EVERYDAY_JUMP));
    if (Toggle(L("Capoeira (FBX)"), A.animationName == "Capoeira")) playCapoeira(); ImGui::SameLine(); ImGui::EndChild(); } else {
  if (ImGui::Button(L("■ Rest pose"))) restPose(); Flow(L("Idle"));
  if (ImGui::Button(L("Idle"))) testMotion("idle", EVERYDAY_IDLE, std::size(EVERYDAY_IDLE)); Flow(L("Walk"));
  if (ImGui::Button(L("Walk"))) testMotion("walk", EVERYDAY_WALK, std::size(EVERYDAY_WALK)); Flow(L("Run"));
  if (ImGui::Button(L("Run"))) testMotion("run", EVERYDAY_RUN, std::size(EVERYDAY_RUN)); Flow(L("Jump"));
  if (ImGui::Button(L("Jump"))) testMotion("jump", EVERYDAY_JUMP, std::size(EVERYDAY_JUMP)); Flow(L("Capoeira (FBX)"));
  if (Toggle(L("Capoeira (FBX)"), A.animationName == "Capoeira")) playCapoeira(); }
  Hint(L("Category"));
  if (phone) { hScrollBegin("##kinds"); for (auto& k : A.db.kinds) { const char* kl = (g_lang == Lang::ID ? k.labelId : k.label).c_str(); bool on = A.kinds.count(k.id); if (Toggle(kl, on)) { if (on) A.kinds.erase(k.id); else A.kinds.insert(k.id); A.listDirty = true; } ImGui::SameLine(); } ImGui::EndChild(); }
  else { bool firstKind = true; for (auto& k : A.db.kinds) { const char* kl = (g_lang == Lang::ID ? k.labelId : k.label).c_str(); if (!firstKind) Flow(kl); firstKind = false; bool on = A.kinds.count(k.id); if (Toggle(kl, on)) { if (on) A.kinds.erase(k.id); else A.kinds.insert(k.id); A.listDirty = true; } } }
  if (ImGui::Checkbox(L("This template only"), &A.onlyTemplate)) A.listDirty = true;
  if (A.listDirty) rebuildList();
  if (phone) {   // two columns of cards: name + category, the playing one highlighted; the list fills the sheet
    if (A.hasAnim) { ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.45f, 1), "▶ %s", A.animationName.c_str()); ImGui::SameLine(); ImGui::TextDisabled("%s", T("{f} frames · {b} bones", { {"f", std::to_string(A.anim.frames.size())}, {"b", std::to_string(A.anim.nBones)} }).c_str()); }
    ImGui::BeginChild("##cards", ImVec2(0, std::max(px(180), ImGui::GetContentRegionAvail().y)), 0);
    const float sp = ImGui::GetStyle().ItemSpacing.x, cw = (ImGui::GetContentRegionAvail().x - sp) / 2, chh = ImGui::GetTextLineHeight() * 2 + px(16);
    ImGuiListClipper rows; rows.Begin(((int)A.list.size() + 1) / 2, chh + ImGui::GetStyle().ItemSpacing.y);
    while (rows.Step()) for (int r = rows.DisplayStart; r < rows.DisplayEnd; r++) for (int c = 0; c < 2; c++) {
      const int i = r * 2 + c; if (i >= (int)A.list.size()) break; if (c) ImGui::SameLine();
      if (motionCard(*A.list[i], cw, chh)) playMotion(*A.list[i]);
    }
    ImGui::EndChild();
    return;
  }
  ImGui::BeginChild("##list", ImVec2(0, std::max(px(160), ImGui::GetContentRegionAvail().y - px(250))), ImGuiChildFlags_Borders);
  ImGuiListClipper clip; clip.Begin((int)A.list.size());
  while (clip.Step()) for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
    const MotionRow* m = A.list[i]; ImGui::PushID(m->id);
    if (ImGui::Selectable(motionLabel(*m).c_str(), A.motion == m)) playMotion(*m);
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - px(70)); ImGui::TextDisabled("%s", kindLabel(A.db, m->kind).c_str());
    ImGui::PopID();
  }
  ImGui::EndChild();
  if (A.hasAnim) { ImGui::Text("%s", A.animationName.c_str()); if (A.motion) ImGui::TextDisabled("%s", T("{f} frames · {b} bones", { {"f", std::to_string(A.motion->frames)}, {"b", std::to_string(A.motion->bones)} }).c_str()); else ImGui::TextDisabled("%s", T("{f} frames · {b} bones", { {"f", std::to_string(A.anim.frames.size())}, {"b", std::to_string(A.anim.nBones)} }).c_str()); if (A.motion && A.T && !A.T->suggested.empty() && !A.T->suggested.count(A.motion->id)) Hint(L("Not a motion of this template: the result is right only if the bone layout is the same.")); }
  else if (A.rigged) ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.45f, 1), "%s", L("Rig ready. Test it with Idle / Walk / Run / Jump above the library."));
}
static void secExport() {
  ImGui::TextUnformatted(L("Export (ZIP)"));
  static int fmt = 0; static bool anim = true; const char* F[3] = { "OBJ + PNG + anim (GLB)", "FBX + PNG + anim", L("GLB (all in one)") }; const char* FK[3] = { "obj", "fbx", "glb" };
  ImGui::SetNextItemWidth(-1); ImGui::Combo("##fmt", &fmt, F, 3);
  ImGui::Checkbox(L("Animation"), &anim); Flow("", px(200));   ImGui::TextDisabled("%s", A.hasAnim ? T("{f} frames · {b} bones · {name}", { {"f", std::to_string(A.anim.frames.size())}, {"b", std::to_string(A.anim.nBones)}, {"name", A.animationName} }).c_str() : L("none (no motion playing)"));
  ImGui::BeginDisabled(!A.rigged || A.busy);
  if (Primary(L("Export ZIP…"))) {
    std::string def = A.imported.name + "_" + FK[fmt] + (anim && A.hasAnim ? "_anim" : "") + ".zip", f = FK[fmt]; bool an = anim;
    platSave(FileKind::Zip, def, [f, an](const std::string& path) { std::string sum; bool ok = exportZip(path, f, an, sum); A.toast(ok ? sum : std::string(L("Export")) + ": " + sum, !ok); return ok; });
  }
  ImGui::EndDisabled();
  Hint(L("Every ZIP also holds <name>_tpose: the rigged base pose (all angle bones at rest), the same pose the animated file uses as its bind pose."));
}
// a motion as a card (phone library): the name on top, the category below; the playing one is blue
static bool motionCard(const MotionRow& m, float w, float h) {
  ImGui::PushID(m.id); const ImVec2 p = ImGui::GetCursorScreenPos(); const bool r = ImGui::InvisibleButton("##card", ImVec2(w, h)); ImGui::PopID();
  const bool on = A.motion == &m, held = ImGui::IsItemActive(); ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), on ? IM_COL32(41, 98, 176, 255) : held ? IM_COL32(52, 63, 78, 255) : IM_COL32(31, 38, 48, 255), px(8));
  if (on) dl->AddRect(p, ImVec2(p.x + w, p.y + h), IM_COL32(120, 180, 255, 255), px(8), 0, px(1.5f));
  const float pad = px(8); dl->PushClipRect(ImVec2(p.x + pad, p.y), ImVec2(p.x + w - pad, p.y + h), true);
  dl->AddText(ImVec2(p.x + pad, p.y + pad), IM_COL32(236, 240, 245, 255), ((on ? "▶ " : "") + motionLabel(m)).c_str());
  dl->AddText(ImVec2(p.x + pad, p.y + pad + ImGui::GetTextLineHeight() + px(2)), IM_COL32(140, 152, 170, 255), (kindLabel(A.db, m.kind) + " · " + std::to_string(m.frames) + "f").c_str());
  dl->PopClipRect();
  return r;
}
static void rightPanel() {
  wpSecondPanel(ImGui::GetContentRegionAvail().x);
  secMotion();
  ImGui::Separator();
  secExport();
}
static const char* viewName() {
  static const char* VN[6] = { "Right", "Left", "Top", "Bottom", "Front", "Back" };
  int ax = A.cam.alignedAxis();
  static std::string vn; vn = std::string(ax >= 0 ? VN[ax] : "User") + (A.cam.ortho ? " Orthographic" : " Perspective");   // dictionary keys
  return T(vn.c_str());   // (T returns its argument when there is no translation: vn must outlive the call)
}
static void viewTools() {
  if (ImGui::Button(L("Front"))) { frameModel(false); A.cam.lookAxis(2, false); } Flow(L("Side"));
  if (ImGui::Button(L("Side"))) { frameModel(false); A.cam.lookAxis(0, false); } Flow(L("Frame"));
  if (ImGui::Button(L("Frame"))) frameModel(false);
  if (A.layout != 1) {   // desktop-only (hidden on phones held upright)
    Flow(L("✥ Move")); if (Toggle(L("✥ Move"), A.moveTool)) A.moveTool = !A.moveTool;
    if (ImGui::IsItemHovered() && !A.touch) ImGui::SetTooltip("%s", L("Move the model (or the selected joints) straight along X / Y / Z with arrows, like in Blender. Drag an arrow."));
  }
  Flow(L("Bones")); if (Toggle(L("Bones"), A.showBones)) A.showBones = !A.showBones;
  Flow(L("Bone colours")); if (Toggle(L("Bone colours"), A.boneColours)) { A.boneColours = !A.boneColours; boneColoursRefresh(); }
  Flow("Persp"); if (Toggle(A.cam.ortho ? "Ortho" : "Persp", A.cam.ortho)) A.cam.ortho = !A.cam.ortho;
  Flow(L("🕘 Session")); if (ImGui::Button(L("🕘 Session"))) sessOpenWindow();
  if (A.layout == 0) {   // hide / show the side columns
    Flow(L("◧ Steps")); if (Toggle(L("◧ Steps"), !A.hideLeft)) A.hideLeft = !A.hideLeft; if (ImGui::IsItemHovered() && !A.touch) ImGui::SetTooltip("%s", L("show / hide the steps panel (left)"));
    Flow(L("Library ◨")); if (Toggle(L("Library ◨"), !A.hideRight)) A.hideRight = !A.hideRight; if (ImGui::IsItemHovered() && !A.touch) ImGui::SetTooltip("%s", L("show / hide the motion library and export (right)"));
  }
  if (A.layout == 0) { Flow(viewName()); ImGui::TextDisabled("%s", viewName()); }   // phones: bottom right of the view
}
static void timeline() {
  if (!A.hasAnim) { ImGui::TextDisabled("%s", L("no motion")); return; }
  if (ImGui::Button(A.playing ? L("Pause") : L("Play"), ImVec2(px(60), 0))) A.playing = !A.playing; ImGui::SameLine();
  if (ImGui::Button(L("Stop"), ImVec2(px(60), 0))) { A.playing = false; A.frame = 0; A.frameAcc = 0; } ImGui::SameLine();
  int n = (int)A.anim.frames.size(); ImGui::SetNextItemWidth(std::max(px(48), ImGui::GetContentRegionAvail().x - px(190)));
  if (ImGui::SliderInt("##f", &A.frame, 0, std::max(0, n - 1))) A.playing = false; ImGui::SameLine();
  ImGui::Text("%d / %d", A.frame + 1, n);
}
static void busyOverlay() {
  bool show = A.busy; std::string label, st, tt; double t0, toastT; bool bad;
  { std::lock_guard<std::mutex> l(A.mu); label = A.busyLabel; st = A.busyStep; t0 = A.busyT0; tt = A.toastText; toastT = A.toastT; bad = A.toastBad; }
  ImGuiIO& io = ImGui::GetIO(); const ImGuiWindowFlags F = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing;
  if (show) {
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x / 2, io.DisplaySize.y - platInsets().b - px(70)), 0, ImVec2(0.5f, 1)); ImGui::SetNextWindowBgAlpha(0.92f);
    ImGui::Begin("##busy", nullptr, F);
    static const char* SPIN = "|/-\\"; ImGui::Text("%c  %s  %s   %.1f s", SPIN[(int)(A.now() * 8) & 3], label.c_str(), st.empty() ? "" : ("· " + st).c_str(), A.now() - t0);
    ImGui::End();
  }
  if (!tt.empty() && A.now() - toastT < (bad ? 6 : 3.5)) {
    const bool phone = A.layout == 1 || A.layout == 2; const float wrap = std::min(px(420), io.DisplaySize.x - px(40));
    ImGui::SetNextWindowPos(phone ? ImVec2(io.DisplaySize.x / 2, io.DisplaySize.y - platInsets().b - px(12)) : ImVec2(io.DisplaySize.x - px(16), io.DisplaySize.y - px(16)), 0, phone ? ImVec2(0.5f, 1) : ImVec2(1, 1)); ImGui::SetNextWindowBgAlpha(0.95f);
    ImGui::Begin("##toast", nullptr, F);
    ImGui::PushTextWrapPos(wrap); ImGui::TextColored(bad ? ImVec4(1, 0.45f, 0.4f, 1) : ImVec4(0.6f, 0.9f, 0.6f, 1), "%s", tt.c_str()); ImGui::PopTextWrapPos();
    ImGui::End();
  }
}

// ---------------------------------------------------------------- layout
// desktop (0): top bar, steps left, library right, 3D view between (side columns can be hidden)
// phone portrait (1): the 3D view on the top half, tabs, then the steps or the library below
// phone landscape (2): the desktop columns, narrower
static bool g_flowNoWrap = false;   // a row that scrolls sideways instead of wrapping (the phone tool row)
void Flow(const char* next, float extra) {
  if (g_flowNoWrap) { ImGui::SameLine(); return; }
  const ImGuiStyle& st = ImGui::GetStyle();
  float w = (next && *next ? ImGui::CalcTextSize(next, nullptr, true).x + st.FramePadding.x * 2 : 0) + extra;
  float right = ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - st.WindowPadding.x - (ImGui::GetCurrentWindow()->ScrollbarY ? st.ScrollbarSize : 0);
  if (ImGui::GetItemRectMax().x + st.ItemSpacing.x + w <= right) ImGui::SameLine();
}
static float g_toolsH = 36, g_timeH = 44;
// ---------------------------------------------------------------- phone editor (portrait): like a video editor app
// a big 3D view, the play bar under it, a scrolling row of tools at the bottom; a tool opens its panel as a bottom
// sheet (tap the tool again or ✕ to close it, drag the handle to resize it). The next step of the workflow is marked.
struct PhoneTool { const char* icon; const char* label; int state; };   // state: 0 normal, 1 done (✓), 2 the next step
static std::vector<PhoneTool> phoneTools() {
  std::vector<PhoneTool> t;
  if (A.tab == 1) {
    const int keys = acKeyCount();
    t = { { "🎞", L("Animation"), 0 }, { "🤸", L("Pose"), 0 }, { "↕", L("Body"), 0 }, { "◆", L("Keys"), keys > 1 ? 1 : 0 }, { "📤", L("Export"), 0 } };
    return t;
  }
  const bool marked = A.stage == Stage::Markers ? markersPlaced() >= (int)HUMAN_MARKERS.size() : A.stage == Stage::Joints || A.stage == Stage::Rigged;
  t = { { "📦", L("Model"), A.hasModel ? 1 : 0 }, { "🦴", L("Skeleton"), A.T ? 1 : 0 }, { "📍", A.stage == Stage::Joints ? L("Joints") : L("Markers"), marked ? 1 : 0 }, { "⚡", "Auto-Rig", A.rigged ? 1 : 0 },
        { "🖌", L("Weights"), 0 }, { "🎬", L("Motion"), A.hasAnim ? 1 : 0 }, { "📤", L("Export"), 0 }, { "🕘", L("Session"), 0 } };
  const int next = !A.hasModel ? 0 : !marked ? 2 : !A.rigged ? 3 : !A.hasAnim ? 5 : -1;
  if (next >= 0) t[next].state = 2;
  return t;
}
static void phoneSection(int s) {
  if (A.tab == 1) { acSection(s); return; }
  switch (s) {
    case 0: secModel(); break;
    case 1: secTemplate(); break;
    case 2: secMarkers(); break;
    case 3: secRig(); break;
    case 4: wpPanel(); break;   // (the pose check is the map in the corner of the 3D view)
    case 5: secMotion(); break;
    case 6: secExport(); break;
  }
}
static void phoneToolbar(float x, float y, float w, float h, bool vertical = false) {
  ImGui::SetNextWindowPos(ImVec2(x, y)); ImGui::SetNextWindowSize(ImVec2(w, h));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(vertical ? 4 : 6), px(4)));
  ImGui::Begin("##phonebar", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | (vertical ? 0 : ImGuiWindowFlags_HorizontalScrollbar) | ImGuiWindowFlags_NoBringToFrontOnFocus);
  const auto tools = phoneTools();
  const float tw = vertical ? w - px(8) : std::max(px(70), (w - px(12)) / (float)tools.size()), th = vertical ? std::clamp((h - px(8)) / (float)tools.size(), px(54), px(68)) : h - px(8);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  for (int i = 0; i < (int)tools.size(); i++) {
    if (i && !vertical) ImGui::SameLine(0, 0);
    if (vertical) ImGui::SetCursorPosY(ImGui::GetStyle().WindowPadding.y + i * th);
    ImGui::PushID(i); const ImVec2 p = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##tool", ImVec2(tw, th))) {
      if (A.tab == 0 && i == 7) sessOpenWindow();
      else if (A.sheet == i) { if (A.sheetMini) A.sheetMini = false; else A.sheet = -1; }
      else { A.sheet = i; A.sheetMini = false; }
    }
    const bool open = A.sheet == i, held = ImGui::IsItemActive(); const PhoneTool& t = tools[i];
    if (open || held) dl->AddRectFilled(ImVec2(p.x + px(3), p.y), ImVec2(p.x + tw - px(3), p.y + th), open ? IM_COL32(41, 98, 176, 255) : IM_COL32(45, 54, 66, 255), px(10));
    const float big = ImGui::GetFontSize() * 1.45f; ImFont* f = ImGui::GetFont();
    ImVec2 is = f->CalcTextSizeA(big, FLT_MAX, 0, t.icon); dl->AddText(f, big, ImVec2(p.x + (tw - is.x) / 2, p.y + px(5)), t.state == 2 && !open ? IM_COL32(240, 160, 33, 255) : IM_COL32(236, 240, 245, 255), t.icon);
    const float small = ImGui::GetFontSize() * 0.82f; ImVec2 ls = f->CalcTextSizeA(small, FLT_MAX, 0, t.label);
    dl->AddText(f, small, ImVec2(p.x + std::max(px(2), (tw - ls.x) / 2), p.y + th - ls.y - px(5)), t.state == 2 && !open ? IM_COL32(240, 160, 33, 255) : IM_COL32(190, 198, 210, 255), t.label);
    if (t.state == 1) dl->AddText(f, small, ImVec2(p.x + tw - px(18), p.y + px(2)), IM_COL32(90, 210, 110, 255), "✓");
    if (t.state == 2 && !open) dl->AddCircleFilled(ImVec2(p.x + tw - px(12), p.y + px(10)), px(4), IM_COL32(240, 160, 33, 255));
    ImGui::PopID();
  }
  ImGui::End(); ImGui::PopStyleVar();
}
static void phoneSheet(float x, float y, float w, float h, float screenH, bool resizable = true) {
  ImGui::SetNextWindowPos(ImVec2(x, y)); ImGui::SetNextWindowSize(ImVec2(w, h));
  ImGui::Begin("##sheet", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar);
  // header: a handle to drag (resize), the title, ✕
  const auto tools = phoneTools(); const PhoneTool& t = tools[std::clamp(A.sheet, 0, (int)tools.size() - 1)];
  const ImVec2 p = ImGui::GetCursorScreenPos(); ImDrawList* dl = ImGui::GetWindowDrawList(); const float hh = ImGui::GetFrameHeight() + px(10);
  ImGui::InvisibleButton("##handle", ImVec2(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - px(8), hh));
  if (resizable && ImGui::IsItemActive()) A.sheetFrac = std::clamp(A.sheetFrac - ImGui::GetIO().MouseDelta.y / screenH, 0.22f, 0.8f);
  if (resizable) dl->AddRectFilled(ImVec2(x + w / 2 - px(22), p.y), ImVec2(x + w / 2 + px(22), p.y + px(4)), IM_COL32(110, 120, 135, 255), px(2));
  dl->AddText(ImVec2(p.x, p.y + px(9)), IM_COL32(236, 240, 245, 255), (std::string(t.icon) + "  " + t.label).c_str());
  ImGui::SameLine(); ImGui::SetCursorPosY(ImGui::GetCursorPosY() + px(4)); if (ImGui::Button("✕", ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight()))) A.sheet = -1;
  ImGui::Separator();
  ImGui::BeginChild("##sheetbody", ImVec2(0, 0), 0); phoneSection(A.sheet); ImGui::EndChild();
  ImGui::End();
}
// the next step opens by itself: a model was loaded -> markers; the rig is done -> motions
static void phoneAutoOpen() {
  static bool hadModel = false; static int rig = -1;
  if (A.hasModel && !hadModel && A.tab == 0 && A.stage == Stage::Markers) { A.sheet = 2; A.hud = 2; }   // (not after a restored, rigged session)
  if (A.rigged && rig != A.rigId && rig >= 0 && A.tab == 0) { A.sheet = 5; if (A.hud == 2) A.hud = -1; }
  hadModel = A.hasModel; rig = A.rigged ? A.rigId : (rig < 0 ? 0 : rig);
}
// tools that work on the 3D view (place markers, paint weights, pose bones): a touch on the view shrinks their panel to
// this floating bar instead of closing it, so the view stays big while the tool stays at hand
static bool toolWorksOnView(int s) { return A.tab == 0 ? s == 2 || s == 4 : s == 1 || s == 2; }
static void cycleMarker(int dir) {
  std::vector<const MarkerDef*> all; for (auto* l : { &HUMAN_MARKERS, &HUMAN_EXTRA }) for (auto& m : *l) all.push_back(&m);
  int i = 0; for (int k = 0; k < (int)all.size(); k++) if (A.active == all[k]->id) i = k;
  A.active = all[(i + dir + (int)all.size()) % all.size()]->id;
}
static void phoneMini(float x, float y, float w, float h) {
  ImGui::SetNextWindowPos(ImVec2(x, y)); ImGui::SetNextWindowSize(ImVec2(w, h)); ImGui::SetNextWindowBgAlpha(0.92f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(8), px(6))); ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, px(10));
  ImGui::Begin("##mini", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollbar);
  auto sl = [] { ImGui::SameLine(); };
  if (ImGui::Button("✕")) A.hud = -1; sl();   // put the tool away
  if (ImGui::Button("▲")) A.sheet = A.hud; sl();   // its full panel
  if (A.tab == 0 && A.hud == 2) {   // markers: which point the next tap places
    if (A.stage == Stage::Markers) {
      if (ImGui::Button("◀")) cycleMarker(-1); sl();
      const MarkerDef* d = A.active.empty() ? nullptr : markerDef(A.active);
      ImGui::AlignTextToFramePadding(); ImGui::TextColored(d ? ImVec4(1, 0.75f, 0.3f, 1) : ImVec4(0.45f, 0.85f, 0.45f, 1), "%s", d ? (std::string("📍 ") + T(d->label) + (A.markers.count(d->id) ? " ✓" : "")).c_str() : L("All markers placed — press Auto-Rig.")); sl();
      if (ImGui::Button("▶")) cycleMarker(1); sl();
      if (ImGui::Button(L("Guess markers"))) guess(); sl();
      if (Primary("Auto-Rig")) startAutoRig();
    } else { ImGui::AlignTextToFramePadding(); ImGui::TextDisabled("%s", L("Adjust the joints, then Auto-Rig")); sl(); if (Primary("Auto-Rig")) startAutoRig(); }
  } else if (A.tab == 0 && A.hud == 4) {   // weights: paint on / off, view only, brush mode, through, locks, undo
    if (Toggle("🖌", wpPainting() && !wpNavOnly())) { if (!wpPainting()) wpSetPaint(true); wpNavOnly() = false; } sl();
    if (Toggle("✋", wpNavOnly())) wpNavOnly() = !wpNavOnly(); sl();   // view only: one finger turns the view
    static const char* MODES[][2] = { { "add", "Add" }, { "sub", "Subtract" }, { "smooth", "Smooth" }, { "clean", "Clean" } };
    for (auto& m : MODES) { if (Toggle(L(m[1]), A.wp.mode == m[0])) A.wp.mode = m[0]; sl(); }
    if (Toggle("◎", wpThrough())) wpThrough() = !wpThrough(); sl();   // through: inner folds
    if (Toggle(wpLockedCount() ? "🔒" : "🔓", wpLockedCount() > 0)) { if (wpLockedCount()) wpUnlockAll(); else wpLockOthers(); } sl();
    ImGui::BeginDisabled(!wpCanUndo(false)); if (ImGui::Button("↶")) wpUndoRedo(false); ImGui::EndDisabled(); sl();
    ImGui::BeginDisabled(!wpCanUndo(true)); if (ImGui::Button("↷")) wpUndoRedo(true); ImGui::EndDisabled();
  } else if (A.tab == 1) {   // pose: rotate / move body, key, undo
    if (Toggle("⟳", acTool() == 0)) acSetTool(0); sl(); if (Toggle("↕", acTool() == 1)) acSetTool(1); sl();
    if (Primary(L("◆ Key"))) acKeyNow(); sl();
    ImGui::BeginDisabled(!acCanUndo(false)); if (ImGui::Button("↶")) acUndoRedo(false); ImGui::EndDisabled(); sl();
    ImGui::BeginDisabled(!acCanUndo(true)); if (ImGui::Button("↷")) acUndoRedo(true); ImGui::EndDisabled(); sl();
    const std::string b = acSelName(); ImGui::AlignTextToFramePadding(); ImGui::TextDisabled("%s", b.empty() ? L("No bone selected") : b.c_str());
  }
  ImGui::End(); ImGui::PopStyleVar(2);
}
// ---------------------------------------------------------------- the tool wheel (phones)
struct WheelItem { const char* icon; std::string label; std::function<void()> fn; bool on = false; int state = 0; };
static void openPanel(int tool) { A.sheet = tool; if (toolWorksOnView(tool)) A.hud = tool; A.wheel = -2; }
static std::vector<WheelItem> wheelItems(int w) {
  std::vector<WheelItem> it;
  if (w < 0) {   // the tools themselves
    const auto t = phoneTools();
    for (int i = 0; i < (int)t.size(); i++) it.push_back({ t[i].icon, t[i].label, [i] {
      if (A.tab == 0 && i == 7) { sessOpenWindow(); A.wheel = -2; return; }   // session: its window
      if (wheelItems(i).size() <= 1) { openPanel(i); return; }               // nothing quick: the panel
      if (toolWorksOnView(i)) { A.hud = i; if (A.sheet != i) A.sheet = -1; }   // its HUD bar replaces another tool's panel
      A.wheel = i; }, A.hud == i || A.sheet == i, t[i].state });
    return it;
  }
  auto panel = [w] { openPanel(w); };
  if (A.tab == 0) switch (w) {
    case 0: it = { { "📂", L("Choose files…"), [] { platOpen(FileKind::Model, true, [](const std::vector<std::string>& f) { if (!f.empty()) openFiles(f); }); } },
                   { "↻", "Y 180", [] { if (!A.hasModel) return; if (A.placed.flipped) A.place.rotY += 180; A.place.autoFace = false; A.place.rotY = std::fmod(A.place.rotY + 180 + 360, 360); doPlace(); } },
                   { "⬚", L("Frame"), [] { frameModel(false); } }, { "⟲", L("Reset position"), [] { resetPosition(); } } }; break;
    case 2: it = { { "🎯", L("Guess markers"), [] { guess(); } }, { "↺", L("Reset markers"), [] { A.markers.clear(); A.active = HUMAN_MARKERS[0].id; } },
                   { "👁", A.hideMarkers ? L("Show") : L("Hide"), [] { A.hideMarkers = !A.hideMarkers; }, A.hideMarkers }, { "⇋", L("Symmetry"), [] { A.symmetry = !A.symmetry; }, A.symmetry } }; break;
    case 3: it = { { "⚡", "Auto-Rig", [] { startAutoRig(); A.wheel = -2; } }, { "✎", L("Edit joints"), [] { if (!A.rigged) return; A.stage = Stage::Joints; A.rigged = false; A.hasAnim = false; wpReset(); for (auto& m : A.meshes) { m.hasSkin = false; m.dropColors(); } } } }; break;
    case 4: { static const char* MODES[][3] = { { "add", "Add", "+" }, { "sub", "Subtract", "−" }, { "smooth", "Smooth", "≈" }, { "clean", "Clean", "⌫" } };
      it = { { "🖌", L("Paint"), [] { if (!wpPainting()) wpSetPaint(true); wpNavOnly() = false; A.wheel = -2; }, wpPainting() && !wpNavOnly() }, { "✋", L("✋ View only"), [] { wpNavOnly() = !wpNavOnly(); }, wpNavOnly() } };
      for (auto& m : MODES) { std::string id = m[0]; it.push_back({ m[2], L(m[1]), [id] { A.wp.mode = id; if (!wpPainting()) wpSetPaint(true); wpNavOnly() = false; A.wheel = -2; }, A.wp.mode == m[0] }); }
      it.push_back({ "◎", L("Through"), [] { wpThrough() = !wpThrough(); }, wpThrough() });
      it.push_back({ wpLockedCount() ? "🔓" : "🔒", wpLockedCount() ? L("Unlock") : L("Lock others"), [] { if (wpLockedCount()) wpUnlockAll(); else wpLockOthers(); }, wpLockedCount() > 0 });
      it.push_back({ "↶", L("Undo"), [] { wpUndoRedo(false); } }); break; }
    case 5: it = { { "■", L("■ Rest pose"), [] { restPose(); } }, { "🧍", L("Idle"), [] { testMotion("idle", EVERYDAY_IDLE, std::size(EVERYDAY_IDLE)); } },
                   { "🚶", L("Walk"), [] { testMotion("walk", EVERYDAY_WALK, std::size(EVERYDAY_WALK)); } }, { "🏃", L("Run"), [] { testMotion("run", EVERYDAY_RUN, std::size(EVERYDAY_RUN)); } },
                   { "🦘", L("Jump"), [] { testMotion("jump", EVERYDAY_JUMP, std::size(EVERYDAY_JUMP)); } }, { "⏯", L("Play / pause"), [] { A.playing = !A.playing; }, A.playing } }; break;
  } else switch (w) {
    case 1: case 2: it = { { "⟳", L("Rotate"), [] { acSetTool(0); }, acTool() == 0 }, { "↕", L("Body"), [] { acSetTool(1); }, acTool() == 1 }, { "◆", L("◆ Key"), [] { acKeyNow(); } },
                           { "↶", L("Undo"), [] { acUndoRedo(false); } }, { "↷", L("Redo"), [] { acUndoRedo(true); } } }; break;
    case 3: it = { { "◆", L("◆ Key"), [] { acKeyNow(); } } }; break;
  }
  if (!it.empty() || true) it.push_back({ "☰", L("Panel"), panel });   // every tool: its full panel
  return it;
}
static void drawWheel(float x0, float y0, float w, float h) {
  if (A.wheel == -2) return;
  ImGui::SetNextWindowPos(ImVec2(x0, y0)); ImGui::SetNextWindowSize(ImVec2(w, h)); ImGui::SetNextWindowBgAlpha(0.6f); ImGui::SetNextWindowFocus();
  ImGui::Begin("##wheel", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
  static int shownFor = -3; static double t0 = 0; if (shownFor != A.wheel) { shownFor = A.wheel; t0 = A.now(); }
  const float a = std::min(1.f, (float)(A.now() - t0) / 0.16f), ease = 1 - (1 - a) * (1 - a) * (1 - a);   // the items fly out
  const auto items = wheelItems(A.wheel); const int n = (int)items.size();
  const ImVec2 c(x0 + w / 2, y0 + h * 0.46f); const float br = px(30), R = std::clamp(std::min(w, h) * 0.34f, px(110), px(170)) * (n > 8 ? 1.08f : 1.f);
  ImDrawList* dl = ImGui::GetWindowDrawList(); ImFont* f = ImGui::GetFont(); const float big = ImGui::GetFontSize() * 1.35f, small = ImGui::GetFontSize() * 0.8f;
  bool any = false; std::function<void()> run;
  auto bubble = [&](ImVec2 p, const char* icon, const std::string& label, bool on, int state, const char* id) {
    ImGui::SetCursorScreenPos(ImVec2(p.x - br, p.y - br)); const bool clicked = ImGui::InvisibleButton(id, ImVec2(br * 2, br * 2)); const bool held = ImGui::IsItemActive(); any |= ImGui::IsItemHovered();
    dl->AddCircleFilled(p, br, on ? IM_COL32(41, 98, 176, 255) : held ? IM_COL32(60, 72, 88, 255) : IM_COL32(32, 39, 49, 245));
    dl->AddCircle(p, br, state == 2 ? IM_COL32(240, 160, 33, 255) : IM_COL32(90, 102, 118, 255), 0, px(state == 2 ? 2.5f : 1.2f));
    ImVec2 is = f->CalcTextSizeA(big, FLT_MAX, 0, icon); dl->AddText(f, big, ImVec2(p.x - is.x / 2, p.y - is.y / 2), IM_COL32(236, 240, 245, 255), icon);
    if (!label.empty()) { ImVec2 ls = f->CalcTextSizeA(small, FLT_MAX, 0, label.c_str()); ImVec2 lp(p.x - ls.x / 2, p.y + br + px(3));
      dl->AddRectFilled(ImVec2(lp.x - px(4), lp.y - px(1)), ImVec2(lp.x + ls.x + px(4), lp.y + ls.y + px(1)), IM_COL32(11, 15, 20, 200), px(4)); dl->AddText(f, small, lp, IM_COL32(220, 228, 238, 255), label.c_str()); }
    if (state == 1) dl->AddText(f, small, ImVec2(p.x + br * 0.55f, p.y - br - px(2)), IM_COL32(90, 210, 110, 255), "✓");
    return clicked;
  };
  for (int i = 0; i < n; i++) {
    const float ang = -1.5707963f + i * 6.2831853f / n; ImVec2 p(c.x + std::cos(ang) * R * ease, c.y + std::sin(ang) * R * ease);
    ImGui::PushID(i); if (bubble(p, items[i].icon, items[i].label, items[i].on, items[i].state, "##it")) run = items[i].fn; ImGui::PopID();
  }
  // the centre: back to the tools (sub-wheel) or close
  const auto tools = phoneTools(); const bool sub = A.wheel >= 0;
  if (bubble(c, sub ? tools[std::clamp(A.wheel, 0, (int)tools.size() - 1)].icon : "✕", sub ? std::string("← ") + L("Tools") : std::string(), false, 0, "##centre")) run = [sub] { A.wheel = sub ? -1 : -2; };
  if (run) run();
  else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !any) A.wheel = -2;   // a tap beside the wheel closes it
  ImGui::End();
  if (run && A.wheel >= 0 && run && false) {}
}
// the floating button that opens the wheel: the icon of the tool in use; orange dot = the next step is waiting
static void drawFab(float x, float y) {
  const float r = px(28); ImGui::SetNextWindowPos(ImVec2(x - r - px(4), y - r - px(4))); ImGui::SetNextWindowSize(ImVec2(r * 2 + px(8), r * 2 + px(8)));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(4), px(4)));
  ImGui::Begin("##fab", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
  if (ImGui::InvisibleButton("##fabb", ImVec2(r * 2, r * 2))) A.wheel = A.wheel == -2 ? -1 : -2;
  const bool held = ImGui::IsItemActive(); ImDrawList* dl = ImGui::GetWindowDrawList(); const ImVec2 c(x, y);
  dl->AddCircleFilled(ImVec2(c.x, c.y + px(2)), r, IM_COL32(0, 0, 0, 90));
  dl->AddCircleFilled(c, r, held ? IM_COL32(255, 186, 70, 255) : IM_COL32(240, 160, 33, 255));
  const auto tools = phoneTools(); const char* icon = A.hud >= 0 && A.hud < (int)tools.size() ? tools[A.hud].icon : "☰";
  ImFont* f = ImGui::GetFont(); const float big = ImGui::GetFontSize() * 1.45f; ImVec2 is = f->CalcTextSizeA(big, FLT_MAX, 0, icon);
  dl->AddText(f, big, ImVec2(c.x - is.x / 2, c.y - is.y / 2), IM_COL32(20, 14, 4, 255), icon);
  bool next = false; for (auto& t : tools) next |= t.state == 2;
  if (next) dl->AddCircleFilled(ImVec2(c.x + r * 0.72f, c.y - r * 0.72f), px(6), IM_COL32(255, 255, 255, 255));
  ImGui::End(); ImGui::PopStyleVar();
}
// the pose check (T-pose painting) as a small map in the top-left corner of the 3D view: drag it to turn its camera
static void poseMiniMap(float vx, float vy, float vw, float vh) {
  if (!A.rigged || !wpMainShowsBind()) return;
  const float w = std::clamp(vw * 0.34f, px(120), px(280)), h = std::min(w * 1.35f, vh * 0.45f), x = vx + px(8), y = vy + px(6);
  ImGui::SetNextWindowPos(ImVec2(x, y)); ImGui::SetNextWindowSize(ImVec2(w, h));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0)); ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
  ImGui::Begin("##posemap", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus);
  ImGui::BringWindowToDisplayBack(ImGui::GetCurrentWindow());   // behind every panel, bar and popup (the drop-down lists stay on top)
  ImGui::InvisibleButton("##orbit", ImVec2(w, h));
  if (ImGui::IsItemActive()) { ImVec2 d = ImGui::GetIO().MouseDelta; touchOrbit(A.wp.cam2, d.x, d.y); }
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), IM_COL32(120, 180, 255, 200), px(6), 0, px(1.5f));
  const std::string t = std::string(L("Pose check")) + (A.hasAnim ? "  ·  " + A.animationName : std::string());
  dl->AddRectFilled(ImVec2(x + 1, y + 1), ImVec2(x + w - 1, y + ImGui::GetTextLineHeight() + px(6)), IM_COL32(11, 15, 20, 170), px(6));
  dl->PushClipRect(ImVec2(x, y), ImVec2(x + w, y + h), true); dl->AddText(ImVec2(x + px(6), y + px(3)), IM_COL32(220, 228, 238, 255), t.c_str()); dl->PopClipRect();
  ImGui::End(); ImGui::PopStyleVar(2);
  // the 3D of the map is drawn by wpDrawSecond (before the UI on these layouts, so the UI stays on top)
  const float H = ImGui::GetIO().DisplaySize.y; A.wp.rx = x; A.wp.ry = H - y - h; A.wp.rw = w; A.wp.rh = h;
  A.wp.vclip[0] = (int)x; A.wp.vclip[1] = (int)(H - y - h); A.wp.vclip[2] = (int)w; A.wp.vclip[3] = (int)h;
  A.wp.hover2 = ImGui::IsItemHovered();
}
static void ui() {
  // W x H: the usable area inside the system bars, notch and keyboard (Android insets; zero on Windows), starting at (ox, oy)
  ImGuiIO& io = ImGui::GetIO(); const Insets ins = platInsets(); const float ox = ins.l, oy = ins.t, W = io.DisplaySize.x - ins.l - ins.r, H = io.DisplaySize.y - ins.t - ins.b;
  // layouts: 0 desktop (three columns), 1 phone portrait (bottom tool bar + bottom sheet), 2 phone landscape
  // (tool rail left + side panel right), 3 tablet / TV (a 3D modelling app: tool rail, big viewport, inspector)
  // auto: Android TV and screens at least 600 dp in their smallest width are tablets; on Windows the window size decides
  const float dW = W / A.ui, dH = H / A.ui, sw = std::min(io.DisplaySize.x, io.DisplaySize.y) / A.ui;
  const int autoLayout = platIsTV() || (A.touch && sw >= 600) ? 3 : A.touch ? (W < H ? 1 : 2) : W < H && dW <= 900 ? 1 : W >= H && dH <= 560 ? 2 : 0;
  A.layout = A.layoutPref == 1 ? (W < H ? 1 : 2) : A.layoutPref == 2 ? 3 : A.layoutPref == 3 ? 0 : autoLayout;
  const bool phone = A.layout == 1, compact = A.layout == 1 || A.layout == 2, rail = A.layout == 2 || A.layout == 3;
  const float top = px(compact ? 38.f : 40.f);
  const ImGuiWindowFlags fixed = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
  // top bar
  ImGui::SetNextWindowPos(ImVec2(ox, oy)); ImGui::SetNextWindowSize(ImVec2(W, top));
  ImGui::Begin("##top", nullptr, fixed | ImGuiWindowFlags_NoScrollbar);
  ImGui::TextColored(ACC, compact ? "Pandu" : "Pandu RigStudio"); ImGui::SameLine(); if (!A.layout) { ImGui::TextDisabled("alpha"); ImGui::SameLine(px(200)); }
  if (Toggle(L("Auto-Rig"), A.tab == 0)) A.tab = 0; ImGui::SameLine(); ImGui::BeginDisabled(!A.rigged); if (Toggle(L("Anim Creator"), A.tab == 1)) A.tab = 1; ImGui::EndDisabled(); if (!A.rigged) A.tab = 0;
  const float gearW = ImGui::GetFrameHeight() + px(4), langW = compact ? 0.f : px(120.f);
  if (!compact) { std::string info = T("{t} templates · {m} motions", { {"t", fmtNum((double)A.db.templates.size())}, {"m", fmtNum((double)A.db.motions.size())} }); float tw = ImGui::CalcTextSize(info.c_str()).x; if (ImGui::GetItemRectMax().x + px(20) + tw + langW + gearW + px(20) < W) { ImGui::SameLine(W - langW - gearW - tw - px(30)); ImGui::TextDisabled("%s", info.c_str()); } }
  if (!compact) { ImGui::SameLine(W - langW - gearW - px(14)); ImGui::SetNextItemWidth(langW);
    if (ImGui::BeginCombo("##lang", g_lang == Lang::ID ? "ID · Indonesia" : "EN · English")) { if (ImGui::Selectable("EN · English", g_lang == Lang::EN)) setLang(Lang::EN); if (ImGui::Selectable("ID · Bahasa Indonesia", g_lang == Lang::ID)) setLang(Lang::ID); ImGui::EndCombo(); } }
  ImGui::SameLine(W - gearW - px(8)); if (ImGui::Button("⚙", ImVec2(gearW - px(4), 0))) ImGui::OpenPopup("##display");
  ImGui::SetNextWindowPos(ImVec2(ox + W - px(6), oy + top), ImGuiCond_Always, ImVec2(1, 0));   // under the ⚙, inside the safe area
  if (ImGui::BeginPopup("##display")) {
    ImGui::TextDisabled("%s", L("Language"));
    if (ImGui::RadioButton("English", g_lang == Lang::EN)) setLang(Lang::EN); if (ImGui::RadioButton("Bahasa Indonesia", g_lang == Lang::ID)) setLang(Lang::ID);
    ImGui::Separator(); ImGui::TextDisabled("%s", L("Layout"));
    static const char* LP[4] = { "Automatic", "Phone", "Tablet", "Desktop" };
    for (int i = 0; i < 4; i++) if (ImGui::RadioButton(L(LP[i]), A.layoutPref == i)) setLayoutPref(i);
    Hint(L("Automatic: tablets and TVs get the 3D modelling layout, phones the editor layout (portrait or landscape)."));
    ImGui::EndPopup();
  }
  ImGui::End();
  auto leftContent = [] { if (A.tab == 1) acLeftPanel(); else leftPanel(); };
  auto rightContent = [] { if (A.tab == 1) acRightPanel(); else rightPanel(); };
  // the centre column: tools, 3D view, timeline (phones: the play bar floats at floatBottom, over the fixed view)
  float cx, cw, cy, ch, floatW = 0, floatBottom = 0;
  bool fab = false; float fabX = 0, fabY = 0;
  if (A.layout == 3) {   // tablet / TV: tool rail on the left, the docked inspector on the right, the view between
    phoneAutoOpen(); if (A.sheet >= (int)phoneTools().size()) A.sheet = -1;
    const float railW = px(78.f), panelW = A.sheet >= 0 ? std::floor(std::clamp(W * 0.32f, px(300), px(440))) : 0;
    phoneToolbar(ox, oy + top, railW, H - top, true);
    cx = ox + railW; cw = W - railW - panelW; cy = oy + top; ch = H - top;
    poseMiniMap(cx, cy + g_toolsH, cw, ch);
    if (A.sheet >= 0) phoneSheet(ox + W - panelW, oy + top, panelW, H - top, H, false);
    floatW = cw; floatBottom = cy + ch;
  } else if (compact) {   // phones: the 3D view takes everything; the panel of a tool floats over it (portrait: from the bottom, landscape: from the right)
    phoneAutoOpen(); if (A.sheet >= (int)phoneTools().size()) A.sheet = -1; if (A.hud >= (int)phoneTools().size()) A.hud = -1;
    const bool hud = A.hud >= 0 && A.sheet < 0, side = A.layout == 2;
    const float sheetH = A.sheet >= 0 && !side ? std::floor(H * A.sheetFrac) : 0, panelW = A.sheet >= 0 && side ? std::floor(W * 0.42f) : 0, hudH = hud ? ImGui::GetFrameHeight() + px(16) : 0;
    cx = ox; cw = W; cy = oy + top; ch = H - top;   // fixed: the panels float over the view
    poseMiniMap(cx, cy + g_toolsH, cw, ch);
    if (A.sheet >= 0) { if (side) phoneSheet(ox + W - panelW, oy + top, panelW, H - top, H, false); else phoneSheet(ox, oy + H - sheetH, W, sheetH, H); }
    if (hud) phoneMini(ox + px(6), oy + H - hudH - px(4), W - px(12), hudH);
    floatW = cw - panelW; floatBottom = oy + H - sheetH - (hud ? hudH + px(8) : 0);
    fab = true; fabX = ox + floatW - px(40); fabY = floatBottom - px(52);   // (moved above the play bar below, once its height is known)
  } else {
    const float left = A.hideLeft ? 0 : px(320.f), right = A.hideRight ? 0 : px(340.f);
    if (left > 0) { ImGui::SetNextWindowPos(ImVec2(ox, oy + top)); ImGui::SetNextWindowSize(ImVec2(left, H - top)); ImGui::Begin("##left", nullptr, fixed); leftContent(); ImGui::End(); }
    if (right > 0) { ImGui::SetNextWindowPos(ImVec2(ox + W - right, oy + top)); ImGui::SetNextWindowSize(ImVec2(right, H - top)); ImGui::Begin("##right", nullptr, fixed); rightContent(); ImGui::End(); }
    cx = ox + left; cw = W - left - right; cy = oy + top; ch = H - top;
  }
  if (!floatW) { floatW = cw; floatBottom = cy + ch; }
  // tool row (transparent, wraps on narrow views) and timeline (grows when its buttons wrap)
  ImGui::SetNextWindowPos(ImVec2(cx, cy)); ImGui::SetNextWindowSizeConstraints(ImVec2(cw, 0), ImVec2(cw, ch * 0.5f));
  ImGui::Begin("##tools", nullptr, (fixed & ~ImGuiWindowFlags_NoResize) | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoScrollbar);
  if (compact) { ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(7), px(4))); ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(4), px(4))); ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 0.84f); }
  if (A.layout != 0) {   // one row that scrolls sideways, so the 3D view keeps its height
    ImGui::BeginChild("##trow", ImVec2(cw - ImGui::GetStyle().WindowPadding.x * 2, ImGui::GetFrameHeight() + px(2)), 0, ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
    g_flowNoWrap = true; viewTools(); g_flowNoWrap = false; ImGui::EndChild();
  } else viewTools();
  g_toolsH = ImGui::GetWindowHeight();
  if (compact) { ImGui::PopFont(); ImGui::PopStyleVar(2); }
  ImGui::End();
  ImGui::SetNextWindowPos(ImVec2(cx, floatBottom), 0, ImVec2(0, 1)); ImGui::SetNextWindowSizeConstraints(ImVec2(floatW, 0), ImVec2(floatW, ch * 0.6f));
  ImGui::Begin("##timeline", nullptr, (fixed & ~ImGuiWindowFlags_NoResize) | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoScrollbar);
  if (compact) { ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(8), px(5))); ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(4), px(5))); ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 0.9f); }
  if (A.tab == 1) acTimeline(); else timeline(); g_timeH = ImGui::GetWindowHeight();
  if (compact) { ImGui::PopFont(); ImGui::PopStyleVar(2); }
  ImGui::End();
  // 3D view rect (GL coordinates: origin bottom-left); the tool row floats over its top
  const float viewBottom = compact ? cy + ch : cy + ch - g_timeH;   // phones: the view runs under the floating bars
  A.vx = cx; A.vw = cw; A.vh = std::max(1.f, viewBottom - cy); A.vy = io.DisplaySize.y - viewBottom;
  A.cam.w = (int)A.vw; A.cam.h = (int)A.vh; g_viewTop = cy + g_toolsH;
  const ImVec2 mp = io.MousePos;
  A.vpHover = mp.x > cx && mp.x < cx + cw && mp.y > g_viewTop && mp.y < viewBottom && !io.WantCaptureMouse;
  // phones: a touch on the 3D view closes the open panel (tools that work on the view shrink to the floating bar)
  // phones: a touch on the 3D view always closes the open panel (the bar of the tool in use stays)
  if (compact && A.sheet >= 0 && A.vpHover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { float ncx, ncy; navCenter(ncx, ncy); if (std::hypot(mp.x - ncx, mp.y - ncy) > navR() + px(40)) A.sheet = -1; }
  if (fab) { drawFab(fabX, floatBottom - g_timeH - px(40)); drawWheel(ox, oy + top, W, H - top); }
  ImDrawList* dl = ImGui::GetBackgroundDrawList(); const ImVec2 info(cx + px(10), g_viewTop + px(2));   // view overlays stay behind panels and popups
  if (A.tab == 0 && A.stage == Stage::Markers && A.hasModel) {   // overlay text
    std::string s = phone ? std::string(T("Step 3: place the markers")) : A.imported.name + "  ·  " + (A.T ? A.T->name : "") + "\n" + T("Step 3: place the markers");
    if (phone && !A.active.empty()) if (const MarkerDef* d = markerDef(A.active)) s = T("Click the model for: {name}", { {"name", T(d->label)} });
    dl->AddText(info, IM_COL32(170, 180, 195, 255), s.c_str());
  }
  if (A.tab == 1) {
    dl->AddText(info, IM_COL32(170, 180, 195, 255), acInfo().c_str());
    std::string mt = acModalText(); if (!mt.empty()) dl->AddText(ImVec2(info.x, info.y + ImGui::GetTextLineHeightWithSpacing()), IM_COL32(255, 211, 77, 255), mt.c_str());
    acKeys();
  } else { if (A.stage == Stage::Rigged) wpDrawLabels(cx, g_viewTop); wpKeys(); }
  if (A.layout) { const char* vn = viewName(); ImVec2 ts = ImGui::CalcTextSize(vn); dl->AddText(ImVec2(cx + floatW - ts.x - px(10), std::min(viewBottom, floatBottom - g_timeH) - ts.y - px(6)), IM_COL32(232, 236, 242, 220), vn); }
  drawNav(); navKeys();
  sessWindow();
  busyOverlay();
}
// touch screens: dragging a panel or a list scrolls it (a press that turns into a vertical drag is not a click)
bool g_scrolling = false;   // touchScroll: a panel or list is being dragged or still gliding
static void touchScroll() {
  if (!A.touch) return;
  ImGuiContext& g = *GImGui; ImGuiIO& io = g.IO;
  // vertical drags scroll panels and lists; horizontal drags scroll rows (the tool bar, chips, test buttons)
  static ImGuiWindow* win = nullptr; static bool on = false, horiz = false; static float vel = 0;
  auto scrollBy = [](ImGuiWindow* w, bool x, float d) { if (x) ImGui::SetScrollX(w, w->Scroll.x - d); else ImGui::SetScrollY(w, w->Scroll.y - d); };
  if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { on = false; vel = 0; win = g.HoveredWindow; }
  if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && win) {
    if (!on) {
      ImVec2 tot = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0);
      const bool v = std::fabs(tot.y) > px(10) && std::fabs(tot.y) > std::fabs(tot.x) * 1.3f, hz = std::fabs(tot.x) > px(10) && std::fabs(tot.x) > std::fabs(tot.y) * 1.3f;
      if (v || hz) {
        ImGuiWindow* w = win; while (w && (hz ? w->ScrollMax.x : w->ScrollMax.y) <= 0 && (w->Flags & ImGuiWindowFlags_ChildWindow)) w = w->ParentWindow;
        if (w && (hz ? w->ScrollMax.x : w->ScrollMax.y) > 0) { win = w; on = true; horiz = hz; ImGui::ClearActiveID(); scrollBy(win, horiz, horiz ? tot.x : tot.y); }
        else if (!hz) win = nullptr;   // (a horizontal drag on a slider stays a slider drag)
      }
    } else { const float d = horiz ? io.MouseDelta.x : io.MouseDelta.y; scrollBy(win, horiz, d); vel = d; }
  } else if (on && win) {   // a fling keeps scrolling for a moment
    vel *= 0.92f; if (std::fabs(vel) < 0.5f) { on = false; win = nullptr; } else scrollBy(win, horiz, vel);
  }
  g_scrolling = on;
}

// ---------------------------------------------------------------- automation (tests)
struct Script { std::string model, tpl, motion, shot, view = "front", wp, log, exportPath, format = "glb", ac, sess, pane; int snap = -1; bool guess = false, rig = false, exit = false; int frame = -1, step = 0, wait = 0; } S;
static void runScript() {
  if (S.step < 0 || A.busy) return;
  if (S.wait > 0) { S.wait--; return; }
  switch (S.step) {
    case 0: S.step++; if (!S.model.empty()) openFiles({ S.model }); break;
    case 1: S.step++; if (!S.tpl.empty()) for (auto& t : A.db.templates) if (t.name == S.tpl || t.nameId == S.tpl) { loadTemplate(t.id); doPlace(); break; } break;
    case 2: S.step++; if (S.guess) guess(); break;
    case 3: S.step++; if (S.rig) startAutoRig(); S.wait = 2; break;
    case 4: if (A.busy) return; S.step++;
      if (!S.motion.empty()) {
        if (S.motion == "walk") testMotion("walk", EVERYDAY_WALK, std::size(EVERYDAY_WALK)); else if (S.motion == "run") testMotion("run", EVERYDAY_RUN, std::size(EVERYDAY_RUN));
        else if (S.motion == "jump") testMotion("jump", EVERYDAY_JUMP, std::size(EVERYDAY_JUMP)); else if (S.motion == "idle") testMotion("idle", EVERYDAY_IDLE, std::size(EVERYDAY_IDLE));
        else if (const MotionRow* m = A.db.motionById(std::atoi(S.motion.c_str()))) playMotion(*m);
        else { const MotionRow* best = nullptr; for (auto& mm : A.db.motions) if (lower(mm.label) == lower(S.motion) && (!best || mm.owner == A.tplId)) best = &mm; if (best) playMotion(*best); }   // by name (the template's own first)
        if (S.frame >= 0) { A.frame = S.frame; A.playing = false; }
      }
      if (!S.wp.empty() && A.rigged) wpAuto(S.wp, S.log);
      if (!S.ac.empty() && A.rigged) { A.tab = 1; acAuto(S.ac, S.log); }
      if (!S.sess.empty()) sessAuto(S.sess, S.log);
      if (S.snap >= 0) { frameModel(false); navSnap(S.snap); S.view = ""; }
      if (!S.exportPath.empty() && A.rigged) { std::string sum; bool ok = exportZip(S.exportPath, S.format, true, sum); appendFile(S.log, std::string(ok ? "export ok: " : "export failed: ") + sum + "\n"); }
      if (!S.model.empty() && !S.view.empty()) { frameModel(false); if (S.view == "side") A.cam.lookAxis(0, false); else A.cam.lookAxis(2, false); }
      if (!S.pane.empty() && S.pane[0] == 'w') A.wheel = std::atoi(S.pane.c_str() + 1);   // phone: the tool wheel (w-1) or the quick tasks of a tool (w4)
      else if (!S.pane.empty()) A.sheet = S.pane == "lib" ? 5 : S.pane == "full" ? -1 : std::atoi(S.pane.c_str());   // phone: which bottom sheet is open
      S.wait = 3; break;
    case 5: S.step++;
      if (!S.shot.empty()) {
        int w, h; platFramebuffer(w, h); std::vector<u8> px((size_t)w * h * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 1); glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        std::vector<u8> flip(px.size()); for (int y = 0; y < h; y++) std::memcpy(&flip[(size_t)y * w * 4], &px[(size_t)(h - 1 - y) * w * 4], (size_t)w * 4);
        stbi_write_png(S.shot.c_str(), w, h, 4, flip.data(), w * 4);
      }
      if (S.exit) platQuit();
      break;
    default: S.step = -1;
  }
}

// ---------------------------------------------------------------- app entry points (the platform layer runs the loop)
void appStyle() {
  ImGuiStyle& st = ImGui::GetStyle(); st = ImGuiStyle(); ImGui::StyleColorsDark(&st);
  st.FrameRounding = 4; st.WindowRounding = 0; st.GrabRounding = 4; st.ScrollbarRounding = 6; st.ItemSpacing = ImVec2(6, 6);
  if (A.touch) { st.FramePadding = ImVec2(9, 7); st.ItemSpacing = ImVec2(8, 8); st.ItemInnerSpacing = ImVec2(8, 6); st.ScrollbarSize = 10; st.GrabMinSize = 18; st.TouchExtraPadding = ImVec2(2, 2); }
  st.Colors[ImGuiCol_WindowBg] = ImVec4(0.086f, 0.106f, 0.133f, 1); st.Colors[ImGuiCol_Header] = ImVec4(0.14f, 0.17f, 0.21f, 1); st.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.2f, 0.25f, 0.31f, 1);
  st.Colors[ImGuiCol_Button] = ImVec4(0.14f, 0.17f, 0.21f, 1); st.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.22f, 0.27f, 0.33f, 1); st.Colors[ImGuiCol_FrameBg] = ImVec4(0.06f, 0.075f, 0.1f, 1); st.Colors[ImGuiCol_CheckMark] = ACC;
  st.Colors[ImGuiCol_PopupBg].w = 1;   // drop-down lists: opaque
  if (A.touch) { st.Colors[ImGuiCol_ButtonHovered] = st.Colors[ImGuiCol_Button]; st.Colors[ImGuiCol_HeaderHovered] = st.Colors[ImGuiCol_Header]; }   // no hover on fingers
  st.ScaleAllSizes(A.ui);
  ImGui::GetIO().MouseDragThreshold = px(A.touch ? 10.f : 6.f);
  A.R.pxScale = A.ui;
}
bool appInit(const std::vector<std::string>& args, std::string& err) {
  { auto d = readFile(appDataDir() + "/settings.json"); Json s = parseJson(std::string(d.begin(), d.end())); if (s["lang"].str() == "id") g_lang = Lang::ID; A.layoutPref = std::clamp((int)s["layout"].num(0), 0, 3); A.navFree = s["navFree"].boolean(platIsTouch()); }
  for (size_t i = 0; i < args.size(); i++) {
    const std::string& a = args[i]; auto next = [&]() { return i + 1 < args.size() ? args[++i] : std::string(); };
    if (a == "--model") S.model = next(); else if (a == "--template") S.tpl = next(); else if (a == "--motion") S.motion = next(); else if (a == "--shot") S.shot = next();
    else if (a == "--guess") S.guess = true; else if (a == "--rig") S.rig = true; else if (a == "--exit") S.exit = true; else if (a == "--frame") S.frame = std::atoi(next().c_str());
    else if (a == "--export") S.exportPath = next(); else if (a == "--format") S.format = next();
    else if (a == "--movetool") A.moveTool = true; else if (a == "--snap") S.snap = std::atoi(next().c_str());
    else if (a == "--ac") S.ac = next(); else if (a == "--sess") S.sess = next(); else if (a == "--pane") S.pane = next();
    else if (a == "--wp") S.wp = next(); else if (a == "--log") S.log = next();
    else if (a == "--view") S.view = next(); else if (a == "--lang") g_lang = next() == "id" ? Lang::ID : Lang::EN;
  }
  appStyle();
  if (!A.R.init(err)) { err = "Shader: " + err; return false; }
  if (!A.db.open(platDbPath(), A.dbErr)) A.toast(std::string(T("Database not ready: ")) + A.dbErr, true);
  else { for (auto& t : A.db.templates) if (t.grp == "human") { loadTemplate(t.id); break; } frameModel(true); sessStart(); }
  return true;
}
void appFrame(double dt) {
  { std::optional<RigResult> r; { std::lock_guard<std::mutex> l(A.mu); if (A.rigDone) { r = std::move(A.rigDone); A.rigDone.reset(); } } if (r) finishRig(*r); }
  tick(dt); if (A.tab == 1) acTick(dt);
  wpTick();   // a finished background mirror is applied here
  sessTick(); platPump();
  A.gesture = platTakeGesture(); A.wp.rw = 0;
  ui(); viewportInput(); touchScroll();
}
// touch screens: the 3D picture is kept in a texture. While a finger works the UI (scrolling a panel, a drop-down, the
// tool wheel) the last picture is shown again instead of drawing the heavy model, so the UI moves at full speed.
static bool uiBusy() {
  if (!A.touch) return false;
  ImGuiContext& g = *GImGui;
  if (g_scrolling || A.wheel != -2 || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) return true;
  if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || !g.IO.WantCaptureMouse || !g.HoveredWindow) return false;
  const char* n = g.HoveredWindow->RootWindow ? g.HoveredWindow->RootWindow->Name : g.HoveredWindow->Name;
  return std::strcmp(n, "##posemap") != 0 && std::strcmp(n, "##timeline") != 0;   // these two move the 3D: keep drawing
}
void appRender(int fbW, int fbH) {
  static GLuint fbo = 0, tex = 0, depth = 0; static int fw = 0, fh = 0; static bool valid = false;
  const bool cache = A.touch;
  if (cache && (fw != fbW || fh != fbH)) {
    if (!fbo) { glGenFramebuffers(1, &fbo); glGenTextures(1, &tex); glGenRenderbuffers(1, &depth); }
    glBindTexture(GL_TEXTURE_2D, tex); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, fbW, fbH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindRenderbuffer(GL_RENDERBUFFER, depth); glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, fbW, fbH);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    glBindFramebuffer(GL_FRAMEBUFFER, 0); fw = fbW; fh = fbH; valid = false;
  }
  // touch screens, dynamic resolution: while the camera moves (turn, pan, zoom, glide) the model is drawn at half size and
  // stretched. Tile-based phone GPUs pay per screen tile, so this is ~3x cheaper; the first still frame is sharp again.
  static GLuint lfbo = 0, ltex = 0, ldepth = 0; static int lw = 0, lh = 0; static M4 lastVP{}; static bool haveVP = false;
  const M4 vpNow = A.cam.viewProj();
  const bool moving = cache && haveVP && std::memcmp(&vpNow, &lastVP, sizeof(M4)) != 0;
  lastVP = vpNow; haveVP = true;
  if (!cache || !valid || !uiBusy()) {
    if (moving) {
      const int w2 = (fbW + 1) / 2, h2 = (fbH + 1) / 2;
      if (lw != w2 || lh != h2) {
        if (!lfbo) { glGenFramebuffers(1, &lfbo); glGenTextures(1, &ltex); glGenRenderbuffers(1, &ldepth); }
        glBindTexture(GL_TEXTURE_2D, ltex); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w2, h2, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glBindRenderbuffer(GL_RENDERBUFFER, ldepth); glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w2, h2);
        glBindFramebuffer(GL_FRAMEBUFFER, lfbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ltex, 0); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, ldepth);
        lw = w2; lh = h2;
      }
      glBindFramebuffer(GL_FRAMEBUFFER, lfbo);
      glViewport(0, 0, w2, h2); glClearColor(0.086f, 0.106f, 0.133f, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      const float px0 = A.R.pxScale; A.R.pxScale = px0 * 0.5f;
      if (A.vw > 10 && A.vh > 10) drawScene(0.5f);
      A.R.pxScale = px0; glDisable(GL_SCISSOR_TEST);
      glBindFramebuffer(GL_READ_FRAMEBUFFER, lfbo); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
      glBlitFramebuffer(0, 0, w2, h2, 0, 0, fbW, fbH, GL_COLOR_BUFFER_BIT, GL_LINEAR);
      glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    } else {
    if (cache) glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, fbW, fbH); glClearColor(0.086f, 0.106f, 0.133f, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (A.vw > 10 && A.vh > 10) drawScene();
    }
    glViewport(0, 0, fbW, fbH); glDisable(GL_DEPTH_TEST);
    if (A.layout != 0) wpDrawSecond();   // phones / tablets: the pose-check map, under the UI (panels and its frame stay on top)
    if (cache) { glBindFramebuffer(GL_FRAMEBUFFER, 0); valid = true; }
  }
  if (cache) {   // the 3D picture (new or kept) onto the screen, then the UI over it
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, fbW, fbH, 0, 0, fbW, fbH, GL_COLOR_BUFFER_BIT, GL_NEAREST); glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, fbW, fbH); glDisable(GL_DEPTH_TEST);
  }
  ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
  if (A.layout == 0) wpDrawSecond();   // over the right panel (its area is kept free by an invisible button)
  runScript();
}
void appShutdown() {
  if (A.worker.joinable()) A.worker.join();
  sessSave(true);
}
