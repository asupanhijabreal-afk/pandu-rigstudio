// Anim Creator: a new animation for the rigged model, key by key, like Blender.
//   pose: click a joint to pick its bone (again: the next bone of that joint), drag to rotate (view axis or X / Y / Z) or
//         use the buttons; mirror, copy / paste, reset; body height
//   keys: full-pose keyframes, slerp per bone; easing smooth / linear / step; loop; auto key; undo / redo
//   project: .anim.json (autosaved per skeleton in %LOCALAPPDATA%\PanduRigStudio\anim)
#include "app.h"
#include "json.h"
#include "imgui.h"
#include "platform.h"
#include <filesystem>
#include <cstring>

namespace {
struct Key { int f = 0; std::vector<float> mats; float posY = 0; std::string ease = "smooth"; };
struct Project { std::string name = "animation"; int frames = 60, fps = 30; bool loop = true; std::vector<Key> keys; };
struct AC {
  int rigId = -1; std::string sig; int nP = 0, nA = 0; std::vector<float> rest; float H = 1;
  Project P; int frame = 0, sel = -1, cycle = -1; std::string axis = "view"; float step = 15; bool autoKey = true, playing = false, showSkel = true;
  std::vector<float> work; float workY = 0; bool dirty = false; Anim clip; double acc = 0;
  std::vector<std::string> undo, redo; std::vector<float> clipMats; float clipY = 0; bool hasClip = false;
  int every = 5; char name[64] = "animation";
  struct Drag { bool on = false; int joint = -1; float cx = 0, cy = 0, a0 = 0; bool moved = false; std::string snap; } drag;
  int tdragKey = -2, tdragTo = -1;
  // Blender-style helpers: rotate rings (X Y Z + view) around the selected joint, move arrow (body height), modal R / G
  int tool = 0; int hoverRing = -1, hoverArrow = 0; struct Ring { bool on = false; int axis = -1; float cx = 0, cy = 0, a0 = 0; std::string snap; } ring;
  struct Modal { int mode = 0; std::string axis = "view"; float cx = 0, cy = 0, a0 = 0, y0 = 0, my0 = 0; std::vector<float> work0; float workY0 = 0; std::string snap; } modal;
  struct Arrow { bool on = false; float my0 = 0, y0 = 0; std::string snap; } arrow;
} C;
const char* tr(const char* s) { return T(s); }

// ---------------------------------------------------------------- math (rigpack.js quatOf / matOf)
void quatOf(const float* m, float* q) {
  float r[3][3]; for (int i = 0; i < 3; i++) { float l = std::sqrt(m[i * 4] * m[i * 4] + m[i * 4 + 1] * m[i * 4 + 1] + m[i * 4 + 2] * m[i * 4 + 2]); if (!l) l = 1; for (int k = 0; k < 3; k++) r[i][k] = m[i * 4 + k] / l; }
  float q00 = r[0][0], q01 = r[1][0], q02 = r[2][0], q10 = r[0][1], q11 = r[1][1], q12 = r[2][1], q20 = r[0][2], q21 = r[1][2], q22 = r[2][2], x, y, z, w, t = q00 + q11 + q22;
  if (t > 0) { float s = 0.5f / std::sqrt(t + 1); w = 0.25f / s; x = (q21 - q12) * s; y = (q02 - q20) * s; z = (q10 - q01) * s; }
  else if (q00 > q11 && q00 > q22) { float s = 2 * std::sqrt(1 + q00 - q11 - q22); w = (q21 - q12) / s; x = 0.25f * s; y = (q01 + q10) / s; z = (q02 + q20) / s; }
  else if (q11 > q22) { float s = 2 * std::sqrt(1 + q11 - q00 - q22); w = (q02 - q20) / s; x = (q01 + q10) / s; y = 0.25f * s; z = (q12 + q21) / s; }
  else { float s = 2 * std::sqrt(1 + q22 - q00 - q11); w = (q10 - q01) / s; x = (q02 + q20) / s; y = (q12 + q21) / s; z = 0.25f * s; }
  float l = std::sqrt(x * x + y * y + z * z + w * w); if (!l) l = 1; q[0] = x / l; q[1] = y / l; q[2] = z / l; q[3] = w / l;
}
void matOf(const float* q, const float* t, float* o) {
  float x = q[0], y = q[1], z = q[2], w = q[3];
  float Q[9] = { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), 2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w), 2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y) };
  float m[16] = { Q[0], Q[3], Q[6], 0, Q[1], Q[4], Q[7], 0, Q[2], Q[5], Q[8], 0, t[0], t[1], t[2], 1 }; std::memcpy(o, m, 64);
}
void slerp(const float* a, const float* b0, float u, float* o) {
  float b[4] = { b0[0], b0[1], b0[2], b0[3] }, d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
  if (d < 0) { for (float& v : b) v = -v; d = -d; }
  float k0, k1; if (d > 0.9995f) { k0 = 1 - u; k1 = u; } else { float th = std::acos(d), s = std::sin(th); k0 = std::sin((1 - u) * th) / s; k1 = std::sin(u * th) / s; }
  float l = 0; for (int i = 0; i < 4; i++) { o[i] = a[i] * k0 + b[i] * k1; l += o[i] * o[i]; } l = std::sqrt(l); if (!l) l = 1; for (int i = 0; i < 4; i++) o[i] /= l;
}
float round6(float v) { return std::round(v * 1e6f) / 1e6f; }
std::vector<float> rounded(const std::vector<float>& a) { std::vector<float> o(a.size()); for (size_t i = 0; i < a.size(); i++) o[i] = round6(a[i]); return o; }

// ---------------------------------------------------------------- project <-> JSON (.anim.json format)
Json toJ(const Project& P) {
  Json j = Json::object(); j.set("v", 1); j.set("name", P.name); j.set("frames", P.frames); j.set("fps", P.fps); j.set("loop", P.loop); j.set("skeleton", C.sig);
  Json ks = Json::array(); for (auto& k : P.keys) { Json o = Json::object(); o.set("f", k.f); Json m = Json::array(); for (float v : k.mats) m.push((double)v); o.set("mats", m); o.set("posY", (double)k.posY); o.set("ease", k.ease); ks.push(o); }
  j.set("keys", ks); return j;
}
bool fromJ(const Json& j, Project& P, std::string& err) {
  if (j["keys"].kind != Json::Arr || j["keys"].a.empty()) { err = tr("Not an animation file"); return false; }
  P = {}; P.name = j["name"].str("animation"); P.frames = std::clamp((int)j["frames"].num(60), 2, 3000); P.fps = (int)j["fps"].num(30); if (P.fps <= 0) P.fps = 30; P.loop = j["loop"].boolean(true);
  const size_t n = 16 * C.nA;
  for (auto& k : j["keys"].a) { Key K; K.f = std::max(0, (int)std::lround(k["f"].num())); K.mats = C.rest; for (size_t i = 0; i < n && i < k["mats"].size(); i++) K.mats[i] = (float)k["mats"][i].num(); K.posY = (float)k["posY"].num(); std::string e = k["ease"].str("smooth"); K.ease = e == "linear" || e == "step" ? e : "smooth"; P.keys.push_back(K); }
  if (!j["skeleton"].str().empty() && j["skeleton"].str() != C.sig) A.toast(tr("This file was made for another skeleton; bones may not match"), true);
  return true;
}
std::string animDir() { std::string d = appDataDir() + "/anim"; std::error_code ec; std::filesystem::create_directories(std::filesystem::u8path(d), ec); return d; }
std::string sigFile() { std::string s = C.sig; for (char& c : s) if (!std::isalnum((unsigned char)c)) c = '_'; return animDir() + "/" + s + ".anim.json"; }
void autosave() { std::string t = toJson(toJ(C.P)); writeFile(sigFile(), t.data(), t.size()); }

// ---------------------------------------------------------------- keys -> frames
Key* keyAt(int f) { for (auto& k : C.P.keys) if (k.f == f) return &k; return nullptr; }
void sortKeys() { std::sort(C.P.keys.begin(), C.P.keys.end(), [](const Key& a, const Key& b) { return a.f < b.f; }); }
void evalPose(int f, std::vector<float>& out, float& posY) {
  auto& P = C.P; auto& keys = P.keys; out.assign(16 * C.nA, 0);
  if (keys.empty()) { out = C.rest; posY = 0; return; }
  const Key *a = nullptr, *b = nullptr; float span = 0, u = 0;
  for (auto& k : keys) { if (k.f <= f) a = &k; if (k.f >= f && !b) b = &k; }
  if (!a && P.loop && keys.size() > 1) { a = &keys.back(); b = &keys[0]; span = b->f + P.frames - a->f; u = (f + P.frames - a->f) / span; }
  else if (!b && P.loop && keys.size() > 1) { a = &keys.back(); b = &keys[0]; span = b->f + P.frames - a->f; u = (f - a->f) / span; }
  else if (!a) a = b; else if (!b) b = a; else { span = (float)(b->f - a->f); u = span ? (f - a->f) / span : 0; }
  const std::string& e = a->ease; u = e == "step" ? 0 : e == "smooth" ? smoothstep01(clampf(u, 0, 1)) : u;
  for (int j = 0; j < C.nA; j++) {
    const int o = j * 16;
    if (a == b || u <= 0) { std::copy(a->mats.begin() + o, a->mats.begin() + o + 16, out.begin() + o); continue; }
    if (u >= 1) { std::copy(b->mats.begin() + o, b->mats.begin() + o + 16, out.begin() + o); continue; }
    float qa[4], qb[4], q[4], tt[3]; quatOf(&a->mats[o], qa); quatOf(&b->mats[o], qb); slerp(qa, qb, u, q);
    for (int k = 0; k < 3; k++) tt[k] = a->mats[o + 12 + k] + (b->mats[o + 12 + k] - a->mats[o + 12 + k]) * u;
    matOf(q, tt, &out[o]);
  }
  posY = a->posY + (b->posY - a->posY) * (a == b ? 0 : u);
}
void rebuild(bool keepWork = false) {
  sortKeys(); C.clip.frames.assign(C.P.frames, {}); C.clip.nBones = C.nA;
  for (int f = 0; f < C.P.frames; f++) evalPose(f, C.clip.frames[f].mats, C.clip.frames[f].posY);
  C.frame = std::min(C.frame, C.P.frames - 1);
  if (!keepWork || C.work.empty()) { C.work = C.clip.frames[C.frame].mats; C.workY = C.clip.frames[C.frame].posY; C.dirty = false; }
  autosave();
}
void snapshot() { std::string s = toJson(toJ(C.P)); if (!C.undo.empty() && C.undo.back() == s) return; C.undo.push_back(s); if (C.undo.size() > 60) C.undo.erase(C.undo.begin()); C.redo.clear(); }
void restoreJ(const std::string& s) { std::string err; fromJ(parseJson(s), C.P, err); C.dirty = false; rebuild(); }
void undo() { if (C.undo.empty()) return; C.redo.push_back(toJson(toJ(C.P))); std::string s = C.undo.back(); C.undo.pop_back(); restoreJ(s); }
void redo() { if (C.redo.empty()) return; C.undo.push_back(toJson(toJ(C.P))); std::string s = C.redo.back(); C.redo.pop_back(); restoreJ(s); }
void setFrame(int f) {
  const int n = C.P.frames; f = ((f % n) + n) % n;
  if (C.dirty) { C.dirty = false; rebuild(); }
  C.frame = f; C.work = C.clip.frames[f].mats; C.workY = C.clip.frames[f].posY;
}
void insertKey() {
  snapshot(); Key* k = keyAt(C.frame); Key d; d.f = C.frame; d.mats = rounded(C.work); d.posY = std::round(C.workY * 1e5f) / 1e5f; d.ease = k ? k->ease : "smooth";
  if (k) *k = d; else C.P.keys.push_back(d);
  C.dirty = false; rebuild(true);
}
void deleteKey(int f) {
  auto it = std::find_if(C.P.keys.begin(), C.P.keys.end(), [&](const Key& k) { return k.f == f; }); if (it == C.P.keys.end()) return;
  if (C.P.keys.size() == 1) { A.toast(tr("The animation needs at least one key"), true); return; }
  snapshot(); C.P.keys.erase(it); rebuild();
}
bool moveKey(int from, int to) { to = std::clamp(to, 0, C.P.frames - 1); if (from == to || keyAt(to)) return false; snapshot(); keyAt(from)->f = to; rebuild(); return true; }
void edited() { C.dirty = true; if (C.autoKey) insertKey(); }

// ---------------------------------------------------------------- pose and bone editing
std::vector<M4> palette() {
  const std::vector<float>& m = C.dirty || C.clip.frames.empty() ? C.work : C.clip.frames[C.frame].mats; float y = C.dirty || C.clip.frames.empty() ? C.workY : C.clip.frames[C.frame].posY;
  return buildPalette(A.fit.skel, m.data(), m.size(), translation(0, y, 0));
}
int parentP(int j) { return A.T->ofA[j]; }
std::vector<int> childAngles(int p) { std::vector<int> o; for (int c : childList(A.T->skel.p[p].child)) if (c < C.nA) o.push_back(c); return o; }
// rotation around an axis as a flat column-major array
M4 rotAxis(V3 ax, float ang) {
  float c = std::cos(ang), s = std::sin(ang), t = 1 - c, x = ax.x, y = ax.y, z = ax.z, tx = t * x, ty = t * y;
  return { tx * x + c, tx * y + s * z, tx * z - s * y, 0, tx * y - s * z, ty * y + c, ty * z + s * x, 0, tx * z + s * y, ty * z - s * x, t * z * z + c, 0, 0, 0, 0, 1 };
}
void rotateBone(int j, V3 axis3, float angle, bool commit) {
  if (j < 0) return; auto pal = palette(); const M4& W = pal[C.nP + j]; int pp = parentP(j); const M4& Wp = pal[pp >= 0 ? pp : 0];
  V3 J = transOf(W); V3 ax = norm(V3{ axis3.x, axis3.y, -axis3.z });
  M4 K = mul(mul(translation(-J.x, -J.y, -J.z), rotAxis(ax, -angle)), translation(J.x, J.y, J.z));
  M4 M = mul(mul(W, K), invert(Wp));
  for (int k = 0; k < 16; k++) if ((k & 3) != 3) C.work[j * 16 + k] = M[k];
  C.dirty = true; if (commit) edited();
}
V3 worldAxis(const std::string& a) { return a == "x" ? V3{ 1, 0, 0 } : a == "y" ? V3{ 0, 1, 0 } : V3{ 0, 0, 1 }; }
void resetBone(int j) { if (j < 0) return; std::copy(C.rest.begin() + j * 16, C.rest.begin() + j * 16 + 16, C.work.begin() + j * 16); C.dirty = true; edited(); }
void resetPose() { C.work = C.rest; C.workY = 0; C.dirty = true; edited(); }
void mirrorPose(bool fromLeft) {
  std::vector<std::pair<int, int>> pairs;
  for (int j = 0; j < C.nA; j++) {
    int p = parentP(j), mp = p >= 0 ? A.T->mirror[p] : -1; if (mp < 0) continue;
    auto kids = childAngles(p), mk = childAngles(mp); auto it = std::find(kids.begin(), kids.end(), j); size_t ix = it - kids.begin(); if (ix >= mk.size()) continue;
    bool isLeft = A.T->joints[p].x > A.T->center.x; if (isLeft == fromLeft) pairs.push_back({ j, mk[ix] });
  }
  if (pairs.empty()) { A.toast(tr("This skeleton has no left/right pairs"), true); return; }
  const float S[3] = { -1, 1, 1 };
  for (auto [a, b] : pairs) for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) { float sr = r < 3 ? S[r] : 1, sc = c < 3 ? S[c] : 1; C.work[b * 16 + r * 4 + c] = C.work[a * 16 + r * 4 + c] * sr * sc; }
  C.dirty = true; edited();
}
void setLength(int n) {
  n = std::clamp(n, 2, 3000); if (n == C.P.frames) return;
  snapshot(); C.P.frames = n; C.P.keys.erase(std::remove_if(C.P.keys.begin(), C.P.keys.end(), [&](const Key& k) { return k.f >= n; }), C.P.keys.end());
  if (C.P.keys.empty()) { Key k; k.mats = rounded(C.rest); C.P.keys.push_back(k); }
  rebuild();
}
void startNew() { snapshot(); std::string nm = C.P.name; C.P = Project{}; C.P.name = nm; Key k; k.mats = rounded(C.rest); C.P.keys.push_back(k); C.frame = 0; rebuild(); A.toast(tr("New animation from the rest pose")); }
void fromMotion() {
  if (!A.hasAnim || A.anim.frames.empty()) { A.toast(tr("Play a motion in the Auto-Rig tab first"), true); return; }
  const int every = std::max(1, C.every), F = (int)A.anim.frames.size(); std::vector<int> fs; for (int f = 0; f < F; f += every) fs.push_back(f); if (fs.back() != F - 1) fs.push_back(F - 1);
  snapshot(); C.P = Project{}; C.P.name = A.animationName.empty() ? "motion" : A.animationName; C.P.frames = F; C.P.fps = 55; C.P.loop = false;
  for (int f : fs) { Key k; k.f = f; k.mats = C.rest; auto& s = A.anim.frames[f].mats; for (size_t i = 0; i < s.size() && i < k.mats.size(); i++) k.mats[i] = s[i]; k.mats = rounded(k.mats); k.posY = std::round(A.anim.frames[f].posY * 1e5f) / 1e5f; k.ease = "linear"; C.P.keys.push_back(k); }
  C.frame = 0; rebuild(); A.toast(T("{n} keys made from the motion", { {"n", std::to_string(fs.size())} }));
}
void openAnim(const std::string& p) { auto d = readFile(p); Project np; std::string err; if (fromJ(parseJson(std::string(d.begin(), d.end())), np, err)) { snapshot(); C.P = np; C.frame = 0; std::snprintf(C.name, sizeof C.name, "%s", C.P.name.c_str()); rebuild(); } else A.toast(err, true); }
}

// ---------------------------------------------------------------- source: the rig of the Auto-Rig tab
static bool acSync() {
  if (!A.rigged || !A.T) return false;
  if (C.rigId == A.rigId) return true;
  C = AC{}; C.rigId = A.rigId; C.nP = (int)A.T->skel.p.size(); C.nA = (int)A.T->skel.a.size(); C.rest = A.fit.mats; C.H = A.tb.size.y ? A.tb.size.y : 1;
  C.sig = std::to_string(C.nP) + "/" + std::to_string(C.nA) + "/" + A.T->name;
  Key k; k.mats = rounded(C.rest); C.P.keys.push_back(k);
  std::vector<u8> saved = readFile(sigFile()); std::string err;
  if (!saved.empty()) { Project p; if (fromJ(parseJson(std::string(saved.begin(), saved.end())), p, err)) C.P = p; }
  std::snprintf(C.name, sizeof C.name, "%s", C.P.name.c_str());
  rebuild(); return true;
}
bool acReady() { return acSync(); }
std::vector<M4> acPalette() { return acSync() ? palette() : std::vector<M4>(); }
void acTick(double dt) {
  if (!acSync() || !C.playing) return;
  C.acc += dt * C.P.fps; int n = (int)C.acc; if (n) { C.acc -= n; C.frame = (C.frame + n) % C.P.frames; C.work = C.clip.frames[C.frame].mats; C.workY = C.clip.frames[C.frame].posY; }
}
static void togglePlay() { if (C.dirty) { C.dirty = false; rebuild(); } C.playing = !C.playing; if (!C.playing) setFrame(C.frame); }
// export: the animation of the Anim Creator as the motion
bool acExport(const std::string& path, const std::string& format, bool animation, std::string& summary) {
  if (!acSync()) return false;
  Anim savedAnim = A.anim; bool savedHas = A.hasAnim; int savedFrame = A.frame; float savedFps = A.fps; const MotionRow* savedMotion = A.motion; std::string savedName = A.animationName;
  A.anim = C.clip; A.hasAnim = true; A.frame = C.frame; A.fps = (float)C.P.fps; A.motion = nullptr; A.animationName = C.P.name;
  bool ok = exportZip(path, format, animation, summary, C.P.name);
  A.anim = std::move(savedAnim); A.hasAnim = savedHas; A.frame = savedFrame; A.fps = savedFps; A.motion = savedMotion; A.animationName = std::move(savedName);
  return ok;
}
std::string acName() { return C.P.name; }


// ---------------------------------------------------------------- Blender-style helpers
//   rotate rings around the selected bone's joint: X red, Y green, Z blue (world axes) and a white ring facing the view;
//   drag a ring = rotate around that axis. Move arrow (green, at the spine root): drag = body height.
//   R = rotate with the mouse (then X / Y / Z locks the axis, again = free), G = move the body up / down;
//   left click or Enter confirms, right click or Esc cancels.
static void togglePlay();
static float pxToWorld(V3 cView) { float d = len(A.cam.eye() - cView); return 2 * d * std::tan(A.cam.fov * 3.14159265f / 360) / std::max(1, A.cam.h) / (A.cam.ortho ? A.cam.zoom : 1.f); }
static V3 ringAxis(int i) { return i == 0 ? V3{ 1, 0, 0 } : i == 1 ? V3{ 0, 1, 0 } : i == 2 ? V3{ 0, 0, 1 } : norm(A.cam.target - A.cam.eye()); }
static void ringBasis(V3 n, V3& u, V3& w) { u = norm(cross(n, std::fabs(n.y) < 0.9f ? V3{ 0, 1, 0 } : V3{ 1, 0, 0 })); w = cross(n, u); }
static bool jointView(V3& c) { if (C.sel < 0) return false; int p = parentP(C.sel); if (p < 0) return false; auto pal = palette(); c = toView(transOf(pal[p])); return true; }
static float ringRadius(int i, V3 c) { return px(i == 3 ? 84.f : 70.f) * pxToWorld(c); }
static int hitRing(float mx, float my) {
  V3 c; if (C.tool != 0 || !jointView(c)) return -1; int best = -1; float bd = px(A.touch ? 16.f : 8.f);
  for (int i = 0; i < 4; i++) { V3 n = ringAxis(i), u, w; ringBasis(n, u, w); float r = ringRadius(i, c);
    for (int k = 0; k < 64; k++) { float t = k * 6.2831853f / 64; float sx, sy; if (!A.cam.project(c + (u * std::cos(t) + w * std::sin(t)) * r, sx, sy)) continue; float d = std::hypot(sx - mx, sy - my); if (d < bd) { bd = d; best = i; } } }
  return best;
}
static bool arrowEnds(V3& a, V3& b) { if (C.tool != 1) return false; auto pal = palette(); a = toView(transOf(pal[0])); b = a + V3{ 0, px(90) * pxToWorld(a), 0 }; return true; }
static bool hitArrow(float mx, float my) {
  V3 a, b; if (!arrowEnds(a, b)) return false; float ax, ay, bx, by; if (!A.cam.project(a, ax, ay) || !A.cam.project(b, bx, by)) return false;
  float vx = bx - ax, vy = by - ay, l2 = vx * vx + vy * vy; float t = l2 > 0 ? clampf(((mx - ax) * vx + (my - ay) * vy) / l2, 0, 1) : 0; return std::hypot(ax + vx * t - mx, ay + vy * t - my) < px(A.touch ? 18.f : 9.f);
}
static float axisSign(V3 axis) { V3 fwd = norm(A.cam.target - A.cam.eye()); float dp = dot(axis, fwd); return std::fabs(dp) < 0.15f ? 1.f : dp > 0 ? 1.f : -1.f; }
static void keyAfterEdit(const std::string& snap) {
  if (!C.autoKey) return;
  C.undo.push_back(snap); C.redo.clear(); Key* k = keyAt(C.frame); Key d; d.f = C.frame; d.mats = rounded(C.work); d.posY = C.workY; d.ease = k ? k->ease : "smooth";
  if (k) *k = d; else C.P.keys.push_back(d); C.dirty = false; rebuild(true);
}
static void modalStart(int mode, float mx, float my) {
  if (mode == 1 && C.sel < 0) { A.toast(tr("Pick a bone first"), true); return; }
  if (C.playing) togglePlay();
  auto& M = C.modal; M = {}; M.mode = mode; M.work0 = C.work; M.workY0 = C.workY; M.snap = toJson(toJ(C.P)); M.my0 = my;
  if (mode == 1) { V3 c; jointView(c); A.cam.project(c, M.cx, M.cy); M.a0 = std::atan2(my - M.cy, mx - M.cx); }
}
static void modalApply(float mx, float my) {
  auto& M = C.modal; C.work = M.work0; C.workY = M.workY0;
  if (M.mode == 1) {
    float a = std::atan2(my - M.cy, mx - M.cx), d = a - M.a0; while (d > 3.14159265f) d -= 6.2831853f; while (d < -3.14159265f) d += 6.2831853f;
    M.y0 = d; V3 axis = M.axis == "view" ? norm(A.cam.target - A.cam.eye()) : worldAxis(M.axis);
    rotateBone(C.sel, axis, d * (M.axis == "view" ? 1.f : axisSign(axis)), false);
  } else if (M.mode == 2) { auto pal = palette(); C.workY = M.workY0 - (my - M.my0) * pxToWorld(toView(transOf(pal[0]))); C.dirty = true; }
}
static void modalEnd(bool ok) {
  auto& M = C.modal; if (!M.mode) return;
  if (!ok) { C.work = M.work0; C.workY = M.workY0; C.dirty = !C.clip.frames.empty() && (C.work != C.clip.frames[C.frame].mats || C.workY != C.clip.frames[C.frame].posY); }
  else keyAfterEdit(M.snap);
  M.mode = 0;
}
std::string acModalText() {
  auto& M = C.modal; if (!M.mode) return "";
  if (M.mode == 1) return strf("%s %s  %.1f°   ·   X / Y / Z: %s   ·   %s", tr("Rotate"), M.axis == "view" ? tr("View (screen)") : (std::string(1, (char)std::toupper(M.axis[0]))).c_str(), M.y0 * 180 / 3.14159265f, tr("axis"), tr("click = OK, Esc = cancel"));
  return strf("%s  %.3f   ·   %s", tr("Body height"), C.workY, tr("click = OK, Esc = cancel"));
}
void acSetTool(int t) { C.tool = t; }
int acTool() { return C.tool; }

// ---------------------------------------------------------------- 3D: skeleton handles, joint picking and dragging
void acDrawOverlay(std::vector<LineVert>& lines, std::vector<LineVert>& pts) {
  if (!acSync()) return;
  auto pal = palette(); int selJoint = C.sel >= 0 ? parentP(C.sel) : -1;
  if (C.showSkel) {
    for (int i = 0; i < C.nP; i++) { V3 v = toView(transOf(pal[i])); pts.push_back({ v.x, v.y, v.z, i == selJoint ? abgr(0x33ffee) : abgr(0xffb340) }); }
    for (int j = 0; j < C.nA; j++) { int a = parentP(j); if (a < 0) continue; for (int k : childList(A.T->skel.a[j].child)) if (k < C.nP) { V3 p = toView(transOf(pal[a])), q = toView(transOf(pal[k])); u32 c = j == C.sel ? abgr(0x33ffee) : abgr(0xffcc33); lines.push_back({ p.x, p.y, p.z, c }); lines.push_back({ q.x, q.y, q.z, c }); } }
  }
  auto seg = [&](V3 p, V3 q, u32 c) { lines.push_back({ p.x, p.y, p.z, c }); lines.push_back({ q.x, q.y, q.z, c }); };
  V3 c; const bool rotModal = C.modal.mode == 1;
  if ((C.tool == 0 || rotModal) && jointView(c)) {
    static const u32 COL[4] = { 0xe5484d, 0x7fba3c, 0x3d8fe0, 0xffffff };
    for (int i = 0; i < 4; i++) {
      if (rotModal && !(C.modal.axis == "view" ? i == 3 : (C.modal.axis == "x" ? i == 0 : C.modal.axis == "y" ? i == 1 : i == 2))) continue;
      bool hot = (C.ring.on && C.ring.axis == i) || (!C.ring.on && C.hoverRing == i) || rotModal;
      u32 col = hot ? abgr(0xffd34d) : abgr(COL[i], i == 3 ? 170 : 230);
      V3 n = ringAxis(i), u, w; ringBasis(n, u, w); float r = ringRadius(i, c);
      for (int k = 0; k < 64; k++) { float t0 = k * 6.2831853f / 64, t1 = (k + 1) * 6.2831853f / 64; seg(c + (u * std::cos(t0) + w * std::sin(t0)) * r, c + (u * std::cos(t1) + w * std::sin(t1)) * r, col); }
    }
  }
  V3 a, b;
  if (arrowEnds(a, b) || C.modal.mode == 2) {
    if (C.modal.mode == 2) { a = toView(transOf(pal[0])); b = a + V3{ 0, px(90) * pxToWorld(a), 0 }; }
    u32 col = C.arrow.on || C.hoverArrow || C.modal.mode == 2 ? abgr(0xffd34d) : abgr(0x7fba3c); float k = pxToWorld(a) * A.ui;
    seg(a, b, col); seg(b, b + V3{ 7 * k, -14 * k, 0 }, col); seg(b, b + V3{ -7 * k, -14 * k, 0 }, col); seg(b, b + V3{ 0, -14 * k, 7 * k }, col); seg(b, b + V3{ 0, -14 * k, -7 * k }, col);
  }
}
bool acViewportInput(float mx, float my) {
  if (!acSync()) return false;
  ImGuiIO& io = ImGui::GetIO();
  if (C.modal.mode) {
    modalApply(mx, my);
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) modalEnd(true);
    else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) modalEnd(false);
    return true;
  }
  if (!C.ring.on && !C.arrow.on && !C.drag.on) { C.hoverRing = hitRing(mx, my); C.hoverArrow = hitArrow(mx, my); }
  // gizmo drags
  if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && (C.hoverRing >= 0 || C.hoverArrow)) {
    if (C.playing) togglePlay();
    if (C.hoverRing >= 0) { V3 c; jointView(c); C.ring = {}; C.ring.on = true; C.ring.axis = C.hoverRing; A.cam.project(c, C.ring.cx, C.ring.cy); C.ring.a0 = std::atan2(my - C.ring.cy, mx - C.ring.cx); C.ring.snap = toJson(toJ(C.P)); }
    else { C.arrow = {}; C.arrow.on = true; C.arrow.my0 = my; C.arrow.y0 = C.workY; C.arrow.snap = toJson(toJ(C.P)); }
    return true;
  }
  if (C.ring.on) {
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      float a = std::atan2(my - C.ring.cy, mx - C.ring.cx), d = a - C.ring.a0; C.ring.a0 = a; if (d > 3.14159265f) d -= 6.2831853f; if (d < -3.14159265f) d += 6.2831853f;
      if (std::fabs(d) > 1e-5f) { V3 ax = ringAxis(C.ring.axis); rotateBone(C.sel, ax, d * (C.ring.axis == 3 ? 1.f : axisSign(ax)), false); }
    } else { C.ring.on = false; keyAfterEdit(C.ring.snap); }
    return true;
  }
  if (C.arrow.on) {
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) { auto pal = palette(); C.workY = C.arrow.y0 - (my - C.arrow.my0) * pxToWorld(toView(transOf(pal[0]))); C.dirty = true; }
    else { C.arrow.on = false; keyAfterEdit(C.arrow.snap); }
    return true;
  }
  auto pal = palette();
  if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    int best = -1; float bd = px(A.touch ? 26.f : 14.f), bx = 0, by = 0;
    for (int i = 0; i < C.nP; i++) { float sx, sy; if (!A.cam.project(toView(transOf(pal[i])), sx, sy)) continue; float d = std::hypot(sx - mx, sy - my); if (d < bd) { bd = d; best = i; bx = sx; by = sy; } }
    if (best < 0) return false;
    auto kids = childAngles(best); if (kids.empty()) return true;
    auto cur = std::find(kids.begin(), kids.end(), C.sel);
    C.sel = cur == kids.end() ? kids[0] : C.cycle == best ? kids[(cur - kids.begin() + 1) % kids.size()] : C.sel;
    if (C.playing) togglePlay();
    C.drag = {}; C.drag.on = true; C.drag.joint = best; C.drag.cx = bx; C.drag.cy = by; C.drag.a0 = std::atan2(my - by, mx - bx); C.drag.snap = toJson(toJ(C.P));
    return true;
  }
  if (C.drag.on && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    float a = std::atan2(my - C.drag.cy, mx - C.drag.cx), d = a - C.drag.a0; C.drag.a0 = a;
    if (d > 3.14159265f) d -= 6.2831853f; if (d < -3.14159265f) d += 6.2831853f;
    if (std::hypot(mx - C.drag.cx, my - C.drag.cy) >= 6 && std::fabs(d) > 1e-5f) {
      V3 fwd = norm(A.cam.target - A.cam.eye()), axis = fwd; float sgn = 1;
      if (C.axis != "view") { axis = worldAxis(C.axis); sgn = axisSign(axis); }
      rotateBone(C.sel, axis, d * sgn, false); C.drag.moved = true;
    }
    return true;
  }
  if (C.drag.on && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
    C.cycle = C.drag.moved ? -1 : C.drag.joint;
    if (C.drag.moved) keyAfterEdit(C.drag.snap);
    C.drag.on = false; return true;
  }
  (void)io; return C.drag.on;
}
void acKeys() {
  if (!acSync() || ImGui::GetIO().WantTextInput) return;
  ImGuiIO& io = ImGui::GetIO();
  const float mx = io.MousePos.x - A.vx, my = io.MousePos.y - (io.DisplaySize.y - A.vy - A.vh);
  if (C.modal.mode) {
    if (C.modal.mode == 1) for (auto [key, ax] : { std::pair<ImGuiKey, const char*>{ ImGuiKey_X, "x" }, { ImGuiKey_Y, "y" }, { ImGuiKey_Z, "z" } }) if (ImGui::IsKeyPressed(key)) C.modal.axis = C.modal.axis == ax ? "view" : ax;
    if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) modalEnd(true);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) modalEnd(false);
    return;
  }
  if (!io.KeyCtrl && !io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_R)) { modalStart(1, mx, my); return; }
  if (!io.KeyCtrl && !io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_G)) { modalStart(2, mx, my); return; }
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z)) { if (io.KeyShift) redo(); else undo(); }
  else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y)) redo();
  else if (ImGui::IsKeyPressed(ImGuiKey_I)) { if (io.KeyAlt) deleteKey(C.frame); else insertKey(); }
  else if (ImGui::IsKeyPressed(ImGuiKey_Space)) togglePlay();
  else if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) setFrame(C.frame - 1);
  else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) setFrame(C.frame + 1);
  else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) { int f = C.P.keys.back().f; for (auto& k : C.P.keys) if (k.f < C.frame) f = k.f; setFrame(f); }
  else if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) { int f = C.P.keys[0].f; for (auto& k : C.P.keys) if (k.f > C.frame) { f = k.f; break; } setFrame(f); }
}

// ---------------------------------------------------------------- panels
static void acSecAnim() {
  {
    ImGui::TextUnformatted(tr("Name")); ImGui::SameLine(px(90)); ImGui::SetNextItemWidth(-1);
    if (ImGui::InputText("##nm", C.name, sizeof C.name, ImGuiInputTextFlags_EnterReturnsTrue) || (ImGui::IsItemDeactivatedAfterEdit())) { snapshot(); C.P.name = C.name[0] ? C.name : "animation"; rebuild(true); }
    int len = C.P.frames; ImGui::TextUnformatted(tr("Length")); ImGui::SameLine(px(90)); ImGui::SetNextItemWidth(px(100)); if (ImGui::InputInt("##len", &len, 1, 10, ImGuiInputTextFlags_EnterReturnsTrue)) setLength(len); ImGui::SameLine(); ImGui::TextDisabled("%s", tr("frames"));
    static const int FPS[] = { 12, 24, 25, 30, 50, 55, 60 }; ImGui::TextUnformatted(tr("Speed")); ImGui::SameLine(px(90)); ImGui::SetNextItemWidth(px(100));
    if (ImGui::BeginCombo("##fps", (std::to_string(C.P.fps) + " fps").c_str())) { for (int f : FPS) if (ImGui::Selectable((std::to_string(f) + " fps").c_str(), f == C.P.fps)) { snapshot(); C.P.fps = f; rebuild(true); } ImGui::EndCombo(); }
    if (ImGui::Checkbox(tr("Loop"), &C.P.loop)) { snapshot(); rebuild(); } Hint(tr("the last key blends back into the first"));
    if (ImGui::Button(tr("New (rest pose)"))) startNew(); Flow(tr("Save…"));
    if (ImGui::Button(tr("Save…"))) { std::string t = toJson(toJ(C.P), true); platSave(FileKind::Anim, C.P.name + ".anim.json", [t](const std::string& p) { return writeFile(p, t.data(), t.size()); }); } Flow(tr("Open…"));
    if (ImGui::Button(tr("Open…"))) platOpen(FileKind::Anim, false, [](const std::vector<std::string>& f) { if (!f.empty() && acSync()) openAnim(f[0]); });
    if (ImGui::Button(tr("From Auto-Rig motion"))) fromMotion(); Flow(tr("key every"), px(70)); ImGui::TextDisabled("%s", tr("key every")); ImGui::SameLine(); ImGui::SetNextItemWidth(px(60)); ImGui::InputInt("##ev", &C.every, 0); C.every = std::clamp(C.every, 1, 60);
  }
}
static void acSecPose() {
  {
    Hint(tr("Click a joint in the 3D view to pick its bone (click again for the next bone of the same joint), then drag the joint to rotate. Dragging empty space turns the camera."));
    ImGui::BeginChild("##bones", ImVec2(0, px(150)), ImGuiChildFlags_Borders);
    for (int j = 0; j < C.nA; j++) if (ImGui::Selectable(A.T->namesA[j].c_str(), C.sel == j)) C.sel = j;
    ImGui::EndChild();
    if (C.sel >= 0) ImGui::TextDisabled("%s", T("{name} — turns around joint P{p}", { {"name", A.T->namesA[C.sel]}, {"p", std::to_string(parentP(C.sel))} }).c_str()); else ImGui::TextDisabled("%s", tr("No bone selected"));
    if (Toggle(tr("⟳ Rotate (R)"), C.tool == 0)) C.tool = 0; Flow(tr("↕ Move body (G)")); if (Toggle(tr("↕ Move body (G)"), C.tool == 1)) C.tool = 1;
    Hint(tr("Like Blender: drag a ring (X red, Y green, Z blue, white = view) to turn the bone; R turns with the mouse, then X / Y / Z locks the axis; G moves the body up / down. Click or Enter = OK, Esc or right click = cancel."));
    const char* AX[4] = { "view", "x", "y", "z" }; const char* AXL[4] = { tr("View (screen)"), "X", "Y", "Z" }; int ai = 0; for (int i = 0; i < 4; i++) if (C.axis == AX[i]) ai = i;
    ImGui::TextUnformatted(tr("Drag axis")); ImGui::SameLine(px(110)); ImGui::SetNextItemWidth(-1); if (ImGui::Combo("##ax", &ai, AXL, 4)) C.axis = AX[ai];
    ImGui::TextUnformatted(tr("Step")); ImGui::SameLine(px(110)); ImGui::SetNextItemWidth(px(80)); ImGui::InputFloat("##st", &C.step, 0, 0, "%.0f"); ImGui::SameLine(); ImGui::TextDisabled("%s", tr("degrees per button press"));
    for (const char* a : { "x", "y", "z" }) for (int s : { -1, 1 }) {
      std::string lab = std::string(1, (char)std::toupper(a[0])) + (s > 0 ? "+" : "−");
      if (ImGui::Button(lab.c_str(), ImVec2(px(44), 0))) { if (C.sel < 0) A.toast(tr("Pick a bone first"), true); else rotateBone(C.sel, worldAxis(a), s * C.step * 3.14159265f / 180, true); }
      Flow("X+");
    }
    ImGui::NewLine();
    if (ImGui::Button(tr("Reset bone"))) resetBone(C.sel); Flow(tr("Reset pose")); if (ImGui::Button(tr("Reset pose"))) resetPose();
    if (ImGui::Button(tr("Copy pose"))) { C.clipMats = C.work; C.clipY = C.workY; C.hasClip = true; A.toast(tr("Pose copied")); } Flow(tr("Paste pose"));
    if (ImGui::Button(tr("Paste pose")) && C.hasClip) { C.work = C.clipMats; C.workY = C.clipY; C.dirty = true; edited(); }
    if (ImGui::Button(tr("Mirror left → right"))) mirrorPose(true); Flow(tr("Mirror right → left")); if (ImGui::Button(tr("Mirror right → left"))) mirrorPose(false);
  }
}
static void acSecBody() {
  {
    float y = C.workY / C.H; ImGui::TextUnformatted(tr("Body height")); ImGui::SameLine(px(110)); ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderFloat("##by", &y, -1, 1, "%.3f")) { C.workY = y * C.H; C.dirty = true; }
    if (ImGui::IsItemDeactivatedAfterEdit()) edited();
    Hint(tr("moves the whole body up or down (jumps, crouches)"));
    ImGui::Checkbox(tr("Auto key"), &C.autoKey); Hint(tr("every change is keyed at the current frame"));
    ImGui::Checkbox(tr("Show skeleton"), &C.showSkel);
  }
}
static void acSecKeys() {
  ImGui::TextUnformatted(tr("Keyframes"));
  Hint(tr("Pose, then press ◆ Key (or I). Between keys the motion is filled in automatically. Drag a diamond on the timeline to move a key."));
  ImGui::BeginChild("##keys", ImVec2(0, A.layout != 0 ? px(220) : std::max(px(120), ImGui::GetContentRegionAvail().y - px(200))), ImGuiChildFlags_Borders);
  static const std::map<std::string, const char*> EL = { {"smooth", "Smooth"}, {"linear", "Linear"}, {"step", "Step (hold)"} };
  int del = -1;
  for (auto& k : C.P.keys) { ImGui::PushID(k.f); if (ImGui::Selectable((std::string("◆ ") + tr("frame") + " " + std::to_string(k.f)).c_str(), k.f == C.frame, 0, ImVec2(ImGui::GetContentRegionAvail().x - px(110), 0))) setFrame(k.f); ImGui::SameLine(); ImGui::TextDisabled("%s", tr(EL.at(k.ease))); ImGui::SameLine(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - px(24)); if (ImGui::SmallButton("×")) del = k.f; ImGui::PopID(); }
  ImGui::EndChild(); if (del >= 0) deleteKey(del);
}
static void acSecExport() {
  ImGui::TextUnformatted(tr("Export (ZIP)"));
  static int fmt = 2; static bool anim = true; const char* F[3] = { "OBJ + PNG + anim (GLB)", "FBX + PNG + anim", tr("GLB (all in one)") }; const char* FK[3] = { "obj", "fbx", "glb" };
  ImGui::SetNextItemWidth(-1); ImGui::Combo("##acfmt", &fmt, F, 3); ImGui::Checkbox(tr("Animation"), &anim);
  if (Primary(tr("Export ZIP…"))) { std::string f = FK[fmt]; bool an = anim; platSave(FileKind::Zip, C.P.name + "_" + f + ".zip", [f, an](const std::string& p) { std::string sum; bool ok = acExport(p, f, an, sum); A.toast(sum, !ok); return ok; }); }
}
static bool acNotReady() {
  if (acSync()) return false;
  ImGui::TextWrapped("%s", tr("Rig a model first")); Hint(tr("Open the Auto-Rig tab, rig your model, then come back here.")); return true;
}
void acLeftPanel() {
  if (acNotReady()) return;
  if (ImGui::CollapsingHeader(tr("1. Animation"), ImGuiTreeNodeFlags_DefaultOpen)) acSecAnim();
  if (ImGui::CollapsingHeader(tr("2. Pose"), ImGuiTreeNodeFlags_DefaultOpen)) acSecPose();
  if (ImGui::CollapsingHeader(tr("3. Body & options"), ImGuiTreeNodeFlags_DefaultOpen)) acSecBody();
}
void acRightPanel() { if (!acSync()) return; acSecKeys(); ImGui::Separator(); acSecExport(); }
// phone: one section per bottom sheet (0 animation, 1 pose, 2 body, 3 keyframes, 4 export)
void acSection(int s) { if (acNotReady()) return; if (s == 0) acSecAnim(); else if (s == 1) acSecPose(); else if (s == 2) acSecBody(); else if (s == 3) acSecKeys(); else acSecExport(); }
int acKeyCount() { return acSync() ? (int)C.P.keys.size() : 0; }
// the floating tool bar of the phone layouts (main.cpp)
void acKeyNow() { if (acSync()) insertKey(); }
void acUndoRedo(bool r) { if (!acSync()) return; if (r) redo(); else undo(); }
bool acCanUndo(bool r) { return acSync() && !(r ? C.redo.empty() : C.undo.empty()); }
std::string acSelName() { return acSync() && C.sel >= 0 ? A.T->namesA[C.sel] : std::string(); }
void acTimeline() {
  if (!acSync()) { ImGui::TextDisabled("%s", tr("Rig a model first")); return; }
  auto tb = [](const char* l, const char* tip) { bool r = ImGui::Button(l); if (ImGui::IsItemHovered() && !A.touch) ImGui::SetTooltip("%s", tip); Flow(">>"); return r; };
  if (tb("|<", tr("First frame"))) setFrame(0);
  if (tb("<<", tr("Previous key (↓)"))) { int f = C.P.keys.back().f; for (auto& k : C.P.keys) if (k.f < C.frame) f = k.f; setFrame(f); }
  if (tb("<", tr("Previous frame (←)"))) setFrame(C.frame - 1);
  if (tb(C.playing ? "||" : ">", tr("Play / pause (Space)"))) togglePlay();
  if (tb(">", tr("Next frame (→)"))) setFrame(C.frame + 1);
  if (tb(">>", tr("Next key (↑)"))) { int f = C.P.keys[0].f; for (auto& k : C.P.keys) if (k.f > C.frame) { f = k.f; break; } setFrame(f); }
  if (tb(">|", tr("Last frame"))) setFrame(C.P.frames - 1);
  ImGui::SetNextItemWidth(px(60)); int fr = C.frame; if (ImGui::InputInt("##fr", &fr, 0)) setFrame(fr); ImGui::SameLine(); ImGui::TextDisabled("/ %d", C.P.frames - 1); Flow(tr("◆ Key"));
  if (Primary(tr("◆ Key"))) insertKey(); Flow(tr("Delete key"));
  if (ImGui::Button(tr("Delete key"))) deleteKey(C.frame); Flow("", px(110));
  Key* k = keyAt(C.frame); const char* E[3] = { "smooth", "linear", "step" }; const char* EL[3] = { tr("Smooth"), tr("Linear"), tr("Step (hold)") };
  int ei = 0; if (k) for (int i = 0; i < 3; i++) if (k->ease == E[i]) ei = i;
  ImGui::BeginDisabled(!k); ImGui::SetNextItemWidth(px(110)); if (ImGui::Combo("##ease", &ei, EL, 3) && k) { snapshot(); k->ease = E[ei]; rebuild(true); } ImGui::EndDisabled(); Flow("↶ ↷");
  ImGui::BeginDisabled(C.undo.empty()); if (ImGui::Button("↶")) undo(); ImGui::EndDisabled(); ImGui::SameLine(); ImGui::BeginDisabled(C.redo.empty()); if (ImGui::Button("↷")) redo(); ImGui::EndDisabled();
  if (C.dirty) { ImGui::SameLine(); ImGui::TextColored(ImVec4(1, 0.75f, 0.3f, 1), "%s", tr("unkeyed change (press ◆ Key)")); }
  // track: click / drag = scrub; drag a diamond = move that key
  ImVec2 p = ImGui::GetCursorScreenPos(); float w = ImGui::GetContentRegionAvail().x, h = px(A.touch ? 34.f : 22.f); ImDrawList* dl = ImGui::GetWindowDrawList();
  ImGui::InvisibleButton("##track", ImVec2(w, h));
  const int n = std::max(1, C.P.frames - 1); auto X = [&](int f) { return p.x + w * f / n; }; auto F = [&](float x) { return std::clamp((int)std::lround((x - p.x) / w * n), 0, n); };
  dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(15, 20, 27, 255), 4);
  for (auto& kk : C.P.keys) { float x = X(kk.f); if (C.tdragKey == kk.f && C.tdragTo >= 0) x = X(C.tdragTo); ImVec2 c(x, p.y + h / 2); ImU32 col = kk.f == C.frame ? IM_COL32(51, 255, 238, 255) : IM_COL32(255, 200, 70, 255); const float q = px(A.touch ? 9.f : 6.f); dl->AddQuadFilled(ImVec2(c.x, c.y - q - 1), ImVec2(c.x + q, c.y), ImVec2(c.x, c.y + q + 1), ImVec2(c.x - q, c.y), col); }
  dl->AddLine(ImVec2(X(C.frame), p.y), ImVec2(X(C.frame), p.y + h), IM_COL32(240, 160, 33, 255), 2);
  ImGuiIO& io = ImGui::GetIO();
  if (ImGui::IsItemActivated()) { if (C.playing) togglePlay(); C.tdragKey = -1; for (auto& kk : C.P.keys) if (std::fabs(io.MousePos.x - X(kk.f)) < px(A.touch ? 14.f : 7.f)) C.tdragKey = kk.f; C.tdragTo = -1; setFrame(C.tdragKey >= 0 ? C.tdragKey : F(io.MousePos.x)); }
  if (ImGui::IsItemActive()) { if (C.tdragKey >= 0) C.tdragTo = F(io.MousePos.x); else setFrame(F(io.MousePos.x)); }
  if (ImGui::IsItemDeactivated()) { if (C.tdragKey >= 0 && C.tdragTo >= 0 && C.tdragTo != C.tdragKey) { if (moveKey(C.tdragKey, C.tdragTo)) setFrame(C.tdragTo); } C.tdragKey = -2; C.tdragTo = -1; }
}
std::string acInfo() { return acSync() ? strf("%s  ·  %s %d / %d  ·  %d %s", C.P.name.c_str(), tr("frame"), C.frame, C.P.frames - 1, (int)C.P.keys.size(), tr("keys")) : ""; }

// ---------------------------------------------------------------- automation (tests)
void acAuto(const std::string& actions, const std::string& log) {
  if (!acSync()) return;
  std::string out; size_t i = 0;
  while (i <= actions.size()) {
    size_t j = actions.find(',', i); if (j == std::string::npos) j = actions.size();
    std::string a = actions.substr(i, j - i), k = a.substr(0, a.find('=')), v = a.find('=') == std::string::npos ? "" : a.substr(a.find('=') + 1); i = j + 1;
    if (k == "new") { startNew(); C.P.frames = 40; C.P.name = "wave"; rebuild(); }
    else if (k == "frame") setFrame(std::atoi(v.c_str()));
    else if (k == "bone") C.sel = std::atoi(v.c_str());
    else if (k == "rotz") rotateBone(C.sel, { 0, 0, 1 }, (float)std::atof(v.c_str()) * 3.14159265f / 180, true);
    else if (k == "rotx") rotateBone(C.sel, { 1, 0, 0 }, (float)std::atof(v.c_str()) * 3.14159265f / 180, true);
    else if (k == "mirror") mirrorPose(true);
    else if (k == "key") insertKey();
    else if (k == "undo") undo();
    else if (k == "from") fromMotion();
    else if (k == "export") { std::string sum; bool ok = acExport(v, "glb", true, sum); out += std::string(ok ? "anim export ok: " : "anim export failed: ") + sum + "\n"; }
    else if (k == "state") out += strf("keys %d, frames %d, frame %d, dirty %d\n", (int)C.P.keys.size(), C.P.frames, C.frame, (int)C.dirty);
  }
  appendFile(log, out);
}
