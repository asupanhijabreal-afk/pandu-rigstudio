// Weight paint: heat map of one bone, brush Add / Subtract / Smooth / Clean, bone
// radius (capsule) and Smart clean, Add inside the radius with gradient profiles and joint presets, copy / paste mirrored,
// clickable bone names, undo / redo, and the T-pose with a second, textured pose-check view.
// The weights live in A.weights (4 per vertex) and go straight to the GPU skin buffers.
#include "app.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "json.h"
#include <unordered_map>
#include <tuple>
#include <chrono>

// a mirror computed on a worker thread (pasteMirrored / wpTick)
struct MirrorJob { std::thread th; std::atomic<bool> done{ false }; bool running = false; int dst = -1, miss = 0; std::vector<std::tuple<int, u32, float>> sets; double t0 = 0; };
static MirrorJob MJ;

static WPState& S = A.wp;
static std::vector<std::vector<float>> cols;   // heat / bone colours per mesh (CPU copy)
static const char* tr(const char* s) { return T(s); }
static float H() { return A.tb.size.y ? A.tb.size.y : 1; }
static int nP() { return (int)A.T->skel.p.size(); }
bool wpActive() { return S.on && A.rigged; }
bool wpMainShowsBind() { return S.tpose && A.rigged && A.tab == 0; }   // (the Anim Creator tab has its own view: no pose-check map there)

// ---------------------------------------------------------------- colours
static void heatCol(float w, float* o) {
  if (w <= 0.001f) { o[0] = 0.06f; o[1] = 0.09f; o[2] = 0.32f; return; }
  float h = (1 - w) * 0.66f, s = 0.9f, l = 0.5f, q = l < 0.5f ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
  auto hue = [&](float t) { if (t < 0) t += 1; if (t > 1) t -= 1; if (t < 1.f / 6) return p + (q - p) * 6 * t; if (t < 0.5f) return q; if (t < 2.f / 3) return p + (q - p) * (2.f / 3 - t) * 6; return p; };
  o[0] = hue(h + 1.f / 3); o[1] = hue(h); o[2] = hue(h - 1.f / 3);
}
static float weightOf(int pi, size_t v, int bone) { auto& W = A.weights[pi]; for (int k = 0; k < 4; k++) if (W.b[v * 4 + k] == bone && W.w[v * 4 + k] > 0) return W.w[v * 4 + k]; return 0; }
static bool isLocked(int pi, size_t v) {   // 🔒 the area of a locked bone: the vertex belongs mostly to a locked bone (not the one being painted)
  if (S.locked.empty()) return false; auto& W = A.weights[pi]; const int b = W.b[v * 4]; return b != S.bone && W.w[v * 4] > 0 && S.locked.count(b);
}
static void colourOf(int pi, size_t v, float* o) {
  if (S.on) { heatCol(weightOf(pi, v, S.bone), o); if (isLocked(pi, v)) { o[0] = o[0] * 0.25f + 0.2f; o[1] = o[1] * 0.25f + 0.2f; o[2] = o[2] * 0.25f + 0.22f; } return; }
  auto& W = A.weights[pi]; o[0] = o[1] = o[2] = 0;
  for (int k = 0; k < 4; k++) { float w = W.w[v * 4 + k]; if (w <= 0) continue; auto c = slotColor(W.b[v * 4 + k]); o[0] += w * c[0]; o[1] += w * c[1]; o[2] += w * c[2]; }
}
static void recolourAll() {
  cols.assign(A.meshes.size(), {});
  for (size_t pi = 0; pi < A.meshes.size(); pi++) { auto& c = cols[pi]; c.resize(A.meshes[pi].nv * 3); for (size_t v = 0; v < A.meshes[pi].nv; v++) colourOf((int)pi, v, &c[v * 3]); A.meshes[pi].uploadColors(c); }
}
void boneColoursRefresh() { if (A.rigged && (S.on || A.boneColours)) recolourAll(); }
// a changed range of vertices: GPU skin + colours
static void flush(int pi, size_t lo, size_t hi) {
  if (lo > hi) return;
  A.meshes[pi].updateSkin(A.weights[pi].b, A.weights[pi].w, lo, hi - lo + 1);
  if ((S.on || A.boneColours) && pi < (int)cols.size() && !cols[pi].empty()) { for (size_t v = lo; v <= hi; v++) colourOf(pi, v, &cols[pi][v * 3]); A.meshes[pi].updateColors(cols[pi], lo, hi - lo + 1); }
  S.posedFor.clear();   // the posed copy is stale
}

// ---------------------------------------------------------------- weights of one vertex
static float boneDist(V3 q, int slot) { float d = 1e30f; for (auto& g : S.segs) if (g.slot == slot) d = std::min(d, segDist(q, g)); return d; }
static int nearestOther(V3 q, int bone) { int best = -1; float bd = 1e30f; for (auto& g : S.segs) { if (g.slot == bone) continue; float d = segDist(q, g); if (d < bd) { bd = d; best = g.slot; } } return best >= 0 ? best : bone; }
static void write(int pi, size_t v, std::map<int, float>& inf) {
  auto& W = A.weights[pi];
  std::vector<std::pair<int, float>> top; for (auto& [k, x] : inf) if (x > 1e-3f) top.push_back({ k, x });
  std::sort(top.begin(), top.end(), [](auto& a, auto& b) { return a.second > b.second; }); if (top.size() > 4) top.resize(4);
  if (top.empty()) top.push_back({ W.b[v * 4], 1 });
  float sum = 0; for (auto& t : top) sum += t.second; if (!sum) sum = 1;
  for (int k = 0; k < 4; k++) { W.b[v * 4 + k] = (u16)(k < (int)top.size() ? top[k].first : top[0].first); W.w[v * 4 + k] = k < (int)top.size() ? top[k].second / sum : 0; }
}
static void remember(int pi, size_t v) {
  long long key = (long long)pi << 32 | v; if (S.stroke.count(key)) return;
  WPEdit e{ pi, (u32)v }; auto& W = A.weights[pi]; for (int k = 0; k < 4; k++) { e.b0[k] = W.b[v * 4 + k]; e.w0[k] = W.w[v * 4 + k]; }
  S.stroke[key] = e;
}
static bool setWeight(int pi, size_t v, int bone, float target) {
  auto& W = A.weights[pi]; std::map<int, float> inf;
  for (int k = 0; k < 4; k++) if (W.w[v * 4 + k] > 0) inf[W.b[v * 4 + k]] += W.w[v * 4 + k];
  float cur = inf.count(bone) ? inf[bone] : 0; inf.erase(bone);
  float rest = 0; for (auto& [k, x] : inf) rest += x;
  target = clampf(target, 0, 1);
  if (rest <= 1e-6f) { if (target >= 1) return false; inf[nearestOther(A.placed.parts[pi].pos[v], bone)] = 1 - target; }
  else for (auto& [k, x] : inf) x = x / rest * (1 - target);
  if (target > 0) inf[bone] = target;
  write(pi, v, inf);
  return std::fabs(cur - target) > 1e-6f;
}
static int end() {
  if (S.stroke.empty()) return 0;
  std::vector<WPEdit> rec; rec.reserve(S.stroke.size());
  for (auto& [k, e] : S.stroke) { WPEdit r = e; auto& W = A.weights[e.pi]; for (int q = 0; q < 4; q++) { r.b1[q] = W.b[e.v * 4 + q]; r.w1[q] = W.w[e.v * 4 + q]; } rec.push_back(r); }
  S.stroke.clear(); S.undo.push_back(std::move(rec)); if (S.undo.size() > 40) S.undo.erase(S.undo.begin()); S.redo.clear(); S.ver++;
  return (int)S.undo.back().size();
}
static void undo(bool redo, bool quiet = false) {
  auto& from = redo ? S.redo : S.undo; auto& to = redo ? S.undo : S.redo; if (from.empty()) return;
  auto rec = std::move(from.back()); from.pop_back();
  std::map<int, std::pair<size_t, size_t>> range;
  for (auto& e : rec) { auto& W = A.weights[e.pi]; for (int q = 0; q < 4; q++) { W.b[e.v * 4 + q] = redo ? e.b1[q] : e.b0[q]; W.w[e.v * 4 + q] = redo ? e.w1[q] : e.w0[q]; } auto& r = range.try_emplace(e.pi, (size_t)-1, 0).first->second; r.first = std::min<size_t>(r.first, e.v); r.second = std::max<size_t>(r.second, e.v); }
  for (auto& [pi, r] : range) flush(pi, r.first, r.second);
  to.push_back(std::move(rec)); S.ver++;
  if (!quiet) A.toast(redo ? tr("Redone") : tr("Undone"));
}
// touch: a second finger right after the first one means a gesture, not a stroke: take the first dabs back
static double g_strokeT = 0;
void wpCancelRecentStroke() {
  if (!S.painting || (A.now() - g_strokeT > 0.4 && ImGui::GetIO().MouseDragMaxDistanceSqr[0] > px(16) * px(16))) return;   // young or short
  S.painting = false; if (end()) { undo(false, true); S.redo.pop_back(); S.ver++; }
}

// ---------------------------------------------------------------- posed positions (brush and labels follow the shown pose)
static std::vector<M4> shownPalette() { return wpMainShowsBind() ? A.fit.pal : currentPalette(); }
static void ensurePosed() {
  std::vector<M4> pal = shownPalette();
  if (!S.posedFor.empty() && S.posedFor.size() == pal.size() && std::equal(pal.begin(), pal.end(), S.posedFor.begin())) return;
  auto sk = skinOf(pal); S.posed.assign(A.placed.parts.size(), {});
  for (size_t pi = 0; pi < A.placed.parts.size(); pi++) {
    auto& p = A.placed.parts[pi]; auto& W = A.weights[pi]; auto& out = S.posed[pi]; out.resize(p.nv());
    for (size_t v = 0; v < p.nv(); v++) { V3 r{}; for (int k = 0; k < 4; k++) { float w = W.w[v * 4 + k]; if (w <= 0) continue; r = r + xform(sk[W.b[v * 4 + k]], p.pos[v]) * w; } out[v] = r; }
  }
  S.posedFor = pal;
}
static bool hitPosed(float sx, float sy, V3& out, int* piOut = nullptr, u32* vOut = nullptr) {
  ensurePosed(); V3 o, d; A.cam.ray(sx, sy, o, d); o = fromView(o); d = fromView(d);
  float best = 1e30f; int bpi = -1; u32 btri = 0;
  for (size_t pi = 0; pi < A.placed.parts.size(); pi++) {
    auto& idx = A.placed.parts[pi].index; auto& P = S.posed[pi];
    for (size_t t = 0; t + 2 < idx.size(); t += 3) {
      V3 a = P[idx[t]], b = P[idx[t + 1]], c = P[idx[t + 2]], e1 = b - a, e2 = c - a, h = cross(d, e2); float det = dot(e1, h);
      if (std::fabs(det) < 1e-12f) continue; float f = 1 / det; V3 s = o - a; float u = f * dot(s, h); if (u < 0 || u > 1) continue;
      V3 q = cross(s, e1); float v = f * dot(d, q); if (v < 0 || u + v > 1) continue; float tt = f * dot(e2, q);
      if (tt > 1e-6f && tt < best) { best = tt; bpi = (int)pi; btri = (u32)t; }
    }
  }
  if (bpi < 0) return false;
  out = o + d * best;
  if (piOut) { auto& idx = A.placed.parts[bpi].index; auto& P = S.posed[bpi]; u32 bv = idx[btri]; for (int k = 1; k < 3; k++) if (len(P[idx[btri + k]] - out) < len(P[bv] - out)) bv = idx[btri + k]; *piOut = bpi; *vOut = bv; }
  return true;
}

// ---------------------------------------------------------------- brush
static void dab(V3 c, V3 ro, V3 rd) {   // c: the touched surface point; ro / rd: the view ray through the finger (data space)
  ensurePosed(); const float R = S.radius * H(), R2 = R * R, f0 = S.strength;
  struct Hit { int pi; size_t v; float f; }; std::vector<Hit> hits;
  for (size_t pi = 0; pi < S.posed.size(); pi++) {
    auto& P = S.posed[pi];
    for (size_t v = 0; v < P.size(); v++) {
      float d2;
      if (S.through) { V3 q = P[v] - ro; float t = dot(q, rd); d2 = dot(q, q) - t * t; }   // distance to the ray: every layer under the finger
      else { V3 d = P[v] - c; d2 = dot(d, d); }
      if (d2 < R2 && !isLocked((int)pi, v)) { float q = 1 - d2 / R2; hits.push_back({ (int)pi, v, q * q }); }
    }
  }
  float mean = 0, mw = 0; if (S.mode == "smooth") { for (auto& h : hits) { mean += weightOf(h.pi, h.v, S.bone) * h.f; mw += h.f; } mean = mw ? mean / mw : 0; }
  std::map<int, std::pair<size_t, size_t>> range;
  for (auto& h : hits) {
    float w0 = weightOf(h.pi, h.v, S.bone), k = h.f * f0;
    float target = S.mode == "add" ? w0 + k * (1 - w0) : S.mode == "sub" ? w0 * (1 - k) : S.mode == "smooth" ? w0 + k * (mean - w0) : (h.f > 0.05f ? 0 : w0);
    if (std::fabs(target - w0) < 1e-4f && !(S.mode == "clean" && w0 > 0 && h.f > 0.05f)) continue;
    remember(h.pi, h.v);
    if (setWeight(h.pi, h.v, S.bone, target < 0.01f ? 0 : target > 0.99f ? 1 : target)) { auto& r = range.try_emplace(h.pi, (size_t)-1, 0).first->second; r.first = std::min(r.first, h.v); r.second = std::max(r.second, h.v); }
  }
  for (auto& [pi, r] : range) flush(pi, r.first, r.second);
}
bool wpViewportInput(float mx, float my) {
  if (!wpActive()) return false;
  if (MJ.running) return true;   // a mirror is being computed: the weights must not change meanwhile
  ImGuiIO& io = ImGui::GetIO();
  if (io.KeyAlt) return false;   // Alt+drag turns the view
  // the touched point: on touch screens only while a finger is down (a ray against ~1M triangles costs a lot on a phone)
  // (not while the finger turns the view: that dropped frames on every rotation)
  const bool need = !A.touch || ImGui::IsMouseClicked(ImGuiMouseButton_Left) || (S.painting && ImGui::IsMouseDown(ImGuiMouseButton_Left));
  V3 h; S.hasHit = need && hitPosed(mx, my, h); if (S.hasHit) S.hit = h;
  // ✋ view mode (touch): one finger only turns the view, nothing is painted
  if (S.navOnly && !S.painting) { S.hasHit = false; return false; }
  if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    if (io.KeyCtrl) { int pi; u32 v; V3 q; if (hitPosed(mx, my, q, &pi, &v)) { S.bone = A.weights[pi].b[v * 4]; recolourAll(); A.toast(T("Bone: {name}", { {"name", A.T->namesA[S.bone - nP()]} })); } return true; }
    // touch: a stroke starts only on the model; a finger that starts beside it turns the view (like sculpting apps)
    if (A.touch && (!S.hasHit || S.labelPress >= 0)) { S.orbitDrag = true; return false; }
    S.orbitDrag = false; S.painting = true; S.stroke.clear(); g_strokeT = A.now();
  }
  if (S.orbitDrag) { if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) S.orbitDrag = false; return false; }
  if (S.painting && ImGui::IsMouseDown(ImGuiMouseButton_Left) && S.hasHit) { V3 ro, rd; A.cam.ray(mx, my, ro, rd); dab(S.hit, fromView(ro), norm(fromView(rd))); }
  if (S.painting && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) { S.painting = false; int n = end(); if (n) S.stat = T("{n} vertices changed", { {"n", fmtNum(n)} }); }
  return true;   // painting mode: the left button belongs to the brush
}
void wpKeys() {
  if (!wpActive() || ImGui::GetIO().WantTextInput) return;
  ImGuiIO& io = ImGui::GetIO();
  if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) S.radius = std::max(0.005f, S.radius / 1.2f);
  if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) S.radius = std::min(0.25f, S.radius * 1.2f);
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z)) undo(io.KeyShift);
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y)) undo(true);
  if (ImGui::IsKeyPressed(ImGuiKey_Escape)) { S.on = false; boneColoursRefresh(); }
}

// ---------------------------------------------------------------- bone segments in the shown pose
static bool poseSegment(int slot, V3& a, V3& b) {
  int n = 0; V3 sa{}, sb{}; for (auto& g : S.segs) if (g.slot == slot) { if (!n) sa = g.a; sb = sb + g.b; n++; }
  if (!n) return false; sb = sb / (float)n;
  auto pal = shownPalette(); auto sk = skinOf(pal); if ((size_t)slot >= sk.size()) return false;
  a = xform(sk[slot], sa); b = xform(sk[slot], sb); return true;
}
void wpDrawOverlay(std::vector<LineVert>& lines) {
  if (!wpActive()) return;
  // capsule of the selected bone
  V3 a, b; if (S.showCap && S.bone >= 0 && poseSegment(S.bone, a, b)) {
    const float r = S.cap * H(); V3 ax = norm(b - a); if (len(b - a) < 1e-6f) ax = { 0, 1, 0 };
    V3 u = norm(cross(ax, std::fabs(ax.y) < 0.9f ? V3{ 0, 1, 0 } : V3{ 1, 0, 0 })), w = cross(ax, u); const u32 c = abgr(0xffd34d, 150);
    auto L2 = [&](V3 p, V3 q) { V3 va = toView(p), vb = toView(q); lines.push_back({ va.x, va.y, va.z, c }); lines.push_back({ vb.x, vb.y, vb.z, c }); };
    const int N = 20;
    for (int ring = 0; ring <= 4; ring++) { V3 m = a + (b - a) * (ring / 4.f); for (int i = 0; i < N; i++) { float t0 = i * 6.2831853f / N, t1 = (i + 1) * 6.2831853f / N; L2(m + (u * std::cos(t0) + w * std::sin(t0)) * r, m + (u * std::cos(t1) + w * std::sin(t1)) * r); } }
    for (int i = 0; i < 8; i++) { float t = i * 6.2831853f / 8; V3 o = (u * std::cos(t) + w * std::sin(t)) * r; L2(a + o, b + o); L2(a + o, a - ax * r * 0.7f + o * 0.7f); L2(b + o, b + ax * r * 0.7f + o * 0.7f); }
  }
  // brush ring
  if (S.hasHit) {
    const float R = S.radius * H(); V3 f = norm(fromView(A.cam.target - A.cam.eye())), u = norm(cross(f, { 0, 1, 0 })); if (len(u) < 1e-4f) u = { 1, 0, 0 }; V3 w = cross(f, u); const u32 c = 0xffffffffu;
    for (int i = 0; i < 32; i++) { float t0 = i * 6.2831853f / 32, t1 = (i + 1) * 6.2831853f / 32; V3 p = toView(S.hit + (u * std::cos(t0) + w * std::sin(t0)) * R), q = toView(S.hit + (u * std::cos(t1) + w * std::sin(t1)) * R); lines.push_back({ p.x, p.y, p.z, c }); lines.push_back({ q.x, q.y, q.z, c }); }
  }
}
static void selectBone(int slot) { S.bone = slot; recolourAll(); }
void wpDrawLabels(float left, float top) {
  if (!wpActive() || S.segs.empty()) return;
  ImDrawList* dl = ImGui::GetBackgroundDrawList(); ImGuiIO& io = ImGui::GetIO();   // behind panels and popups
  struct Lab { int slot; float x, y; std::string name; }; std::vector<Lab> labs; std::set<int> seen;
  for (auto& g : S.segs) {
    if (seen.count(g.slot)) continue; seen.insert(g.slot);
    V3 a, b; if (!poseSegment(g.slot, a, b)) continue; float sx, sy; if (!A.cam.project(toView((a + b) * 0.5f), sx, sy)) continue;
    std::string n = A.T->namesA[g.slot - nP()]; size_t sp = n.find(' '); if (sp != std::string::npos) n = n.substr(sp + 1);
    labs.push_back({ g.slot, sx + A.vx, sy + (io.DisplaySize.y - A.vy - A.vh), n });
  }
  float cx = 0; for (auto& l : labs) cx += l.x; if (!labs.empty()) cx /= labs.size();
  for (auto& l : labs) {
    const bool on = l.slot == S.bone, leftSide = l.x < cx - 1; const ImU32 dot = on ? IM_COL32(51, 255, 238, 255) : IM_COL32(255, 211, 77, 255);
    ImVec2 p(l.x, l.y); dl->AddCircleFilled(p, px(on ? 7.f : 6.f), IM_COL32(0, 0, 0, 255)); dl->AddCircleFilled(p, px(on ? 5.5f : 4.5f), dot);
    ImVec2 ts = ImGui::CalcTextSize(l.name.c_str()); ImVec2 tp = leftSide ? ImVec2(p.x - px(16) - ts.x, p.y - ts.y / 2 - 1) : ImVec2(p.x + px(10), p.y - ts.y / 2 - 1);
    ImVec2 r0(tp.x - 3, tp.y - 1), r1(tp.x + ts.x + 3, tp.y + ts.y + 1);
    if (S.labels) { const bool lk = S.locked.count(l.slot) && !on; dl->AddRectFilled(r0, r1, IM_COL32(11, 15, 20, 190), 3); dl->AddText(tp, on ? IM_COL32(51, 255, 238, 255) : lk ? IM_COL32(140, 148, 160, 255) : IM_COL32(235, 240, 245, 255), l.name.c_str()); if (lk) dl->AddText(ImVec2(r1.x + px(3), tp.y), IM_COL32(240, 160, 33, 255), "🔒"); }
    // click on the point or the name selects the bone
    bool inside = std::hypot(io.MousePos.x - p.x, io.MousePos.y - p.y) < px(A.touch ? 18.f : 9.f) || (S.labels && io.MousePos.x >= r0.x && io.MousePos.x <= r1.x && io.MousePos.y >= r0.y && io.MousePos.y <= r1.y);
    if (inside && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse) { if (A.touch) S.labelPress = l.slot; else { selectBone(l.slot); S.painting = false; } }
  }
  // touch: a label selects its bone on a tap (released without moving); a drag that starts on a label turns the view
  if (S.labelPress >= 0 && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) { if (io.MouseDragMaxDistanceSqr[0] <= io.MouseDragThreshold * io.MouseDragThreshold) selectBone(S.labelPress); S.labelPress = -1; }
  (void)left; (void)top;
}

// ---------------------------------------------------------------- bone radius and Smart clean
static void limitToRadius() {
  if (S.bone < 0) return; const float R = S.cap * H(); S.stroke.clear(); int n = 0;
  for (size_t pi = 0; pi < A.placed.parts.size(); pi++) {
    size_t lo = (size_t)-1, hi = 0; auto& P = A.placed.parts[pi].pos;
    for (size_t v = 0; v < P.size(); v++) {
      if (weightOf((int)pi, v, S.bone) <= 0 || boneDist(P[v], S.bone) <= R) continue;
      remember((int)pi, v); if (setWeight((int)pi, v, S.bone, 0)) { n++; lo = std::min(lo, v); hi = std::max(hi, v); }
    }
    flush((int)pi, lo, hi);
  }
  end(); S.stat = T("{n} vertices removed from this bone", { {"n", fmtNum(n)} }); A.toast(n ? S.stat : tr("Nothing outside the radius"));
}
static void smartClean() {
  const float Hh = H(); S.stroke.clear(); int n = 0;
  for (size_t pi = 0; pi < A.placed.parts.size(); pi++) {
    size_t lo = (size_t)-1, hi = 0; auto& P = A.placed.parts[pi].pos; auto& W = A.weights[pi];
    for (size_t v = 0; v < P.size(); v++) {
      V3 q = P[v];
      if (W.w[v * 4 + 1] <= 0) {
        float dmin = 1e30f, dOwn = 1e30f; int best = -1;
        for (auto& g : S.segs) { float d = segDist(q, g); if (d < dmin) { dmin = d; best = g.slot; } if (g.slot == W.b[v * 4]) dOwn = std::min(dOwn, d); }
        if (dOwn > 3 * dmin + 0.12f * Hh) { remember((int)pi, v); std::map<int, float> m{ { best, 1.f } }; write((int)pi, v, m); n++; lo = std::min(lo, v); hi = std::max(hi, v); }
        continue;
      }
      std::map<int, float> dist; float dmin = 1e30f;
      for (auto& g : S.segs) { float d = segDist(q, g); dmin = std::min(dmin, d); auto it = dist.find(g.slot); if (it == dist.end() || d < it->second) dist[g.slot] = d; }
      std::map<int, float> inf; bool drop = false;
      for (int k = 0; k < 4; k++) { int s = W.b[v * 4 + k]; float wk = W.w[v * 4 + k]; if (wk <= 0) continue; float ds = dist.count(s) ? dist[s] : 1e30f; if (ds > 2.5f * dmin + 0.05f * Hh) { drop = true; continue; } inf[s] += wk; }
      if (!drop) continue;
      if (inf.empty()) { int best = -1; float bd = 1e30f; for (auto& [s, d] : dist) if (d < bd) { bd = d; best = s; } inf[best] = 1; }
      remember((int)pi, v); write((int)pi, v, inf); n++; lo = std::min(lo, v); hi = std::max(hi, v);
    }
    flush((int)pi, lo, hi);
  }
  end(); S.stat = T("Smart clean: {n} vertices fixed", { {"n", fmtNum(n)} }); A.toast(S.stat);
}

// ---------------------------------------------------------------- add inside the radius: gradients and joint presets
struct Roles { int pelvis = -1, chest = -1, head = -1; int L[6] = { -1,-1,-1,-1,-1,-1 }, R[6] = { -1,-1,-1,-1,-1,-1 }; };   // upper fore hand thigh shin foot
static bool roles(Roles& r) {
  if (!A.T || !A.T->hasHuman) return false;
  const Skel& s = A.T->skel; const HumanMap& Hm = A.T->human; const int np = nP(), nA = (int)s.a.size();
  auto kidP = [&](int p) { for (int c : childList(s.p[p].child)) if (c < nA) return c; return -1; };
  auto kidsA = [&](int j) { std::vector<int> o; for (int c : childList(s.a[j].child)) if (c < np) o.push_back(c); return o; };
  auto sl = [&](int j) { return j < 0 ? -1 : np + j; };
  for (int j : childList(s.p[Hm.hips].child)) { if (j >= nA) continue; auto k = kidsA(j); if (r.pelvis < 0 && std::any_of(k.begin(), k.end(), [&](int c) { return c == Hm.L.hip || c == Hm.R.hip; })) r.pelvis = sl(j); if (r.chest < 0 && std::find(k.begin(), k.end(), Hm.neck) != k.end()) r.chest = sl(j); }
  r.head = sl(kidP(Hm.neck));
  for (int side = 0; side < 2; side++) { const Side& sd = side ? Hm.R : Hm.L; int* o = side ? r.R : r.L; o[0] = sl(kidP(sd.shoulder)); o[1] = sl(kidP(sd.elbow)); o[2] = sl(kidP(sd.wrist)); o[3] = sl(kidP(sd.hip)); o[4] = sl(kidP(sd.knee)); o[5] = sl(kidP(sd.ankle)); }
  return true;
}
static int mirrorSlot(int slot) { Roles r; if (!roles(r)) return -1; for (int k = 0; k < 6; k++) { if (r.L[k] == slot) return r.R[k]; if (r.R[k] == slot) return r.L[k]; } return -1; }
static std::set<int> family(int slot) {
  const Skel& s = A.T->skel; const int np = nP(), j = slot - np; std::set<int> out{ slot };
  for (size_t pi = 0; pi < s.p.size(); pi++) { auto c = childList(s.p[pi].child); if (std::find(c.begin(), c.end(), j) == c.end()) continue; for (size_t ai = 0; ai < s.a.size(); ai++) { auto ac = childList(s.a[ai].child); if (std::find(ac.begin(), ac.end(), (int)pi) != ac.end()) out.insert(np + (int)ai); } }
  for (int c : childList(s.a[j].child)) if (c < np) for (int k : childList(s.p[c].child)) if (k < (int)s.a.size()) out.insert(np + k);
  return out;
}
struct Grad { const char *id, *label, *tip; };
static const Grad GRADS[] = {
  { "root", "Joint A → B: fades in where the bone starts", "joints: the parent bone A meets this bone B (neck, shoulder, elbow, wrist, waist, hip, knee, ankle)" },
  { "tip", "Joint B → C: fades out where the bone ends", "the end of this bone, where its child takes over (e.g. Upper arm at the elbow)" },
  { "both", "Both joints: fades in and out", "short bones between two joints: forearm, shin, neck" },
  { "radial", "Radial smooth: strong at the bone, soft at the edge", "cloth around a limb: skirts, loincloths, wide sleeves, pauldrons" },
  { "linear", "Radial linear: even fade to the edge", "thick armour and padding that should bend softly" },
  { "flat", "Flat: full inside", "rigid pieces that must move with the bone: helmet, bracelet, shoe, belt buckle" },
};
struct Preset { const char *id, *name, *tip; bool side; int role; /* 0 head 1 chest 2 pelvis, 10+k limb k */ const char* grad; float cap, zone; const char* apply; float amount; };
static const Preset PRESETS[] = {
  { "neck", "Neck: Chest ↔ Head", "Collars, scarves, hoods: a soft neck, so the head turns without tearing the clothes.", false, 0, "root", 0.07f, 0.3f, "set", 1 },
  { "shoulder", "Shoulder: Chest ↔ Upper arm", "Shoulders, armpits, armour: a wide blend, so raising the arm does not pull the chest.", true, 10, "root", 0.09f, 0.4f, "set", 1 },
  { "elbow", "Elbow: Upper arm ↔ Forearm", "Tight sleeves: a short blend keeps the elbow crisp.", true, 11, "root", 0.05f, 0.2f, "set", 1 },
  { "wrist", "Wrist: Forearm ↔ Hand", "Gloves, cuffs, bracelets.", true, 12, "root", 0.04f, 0.15f, "set", 1 },
  { "waist", "Waist: Pelvis ↔ Chest", "Belts, belly armour, long tops: the body bends at the waist without a crease.", false, 1, "root", 0.11f, 0.3f, "set", 1 },
  { "hip", "Hip: Pelvis ↔ Thigh", "Trousers and the top of the legs.", true, 13, "root", 0.09f, 0.3f, "set", 1 },
  { "knee", "Knee: Thigh ↔ Shin", "Knee pads, boots, tight trousers.", true, 14, "root", 0.06f, 0.2f, "set", 1 },
  { "ankle", "Ankle: Shin ↔ Foot", "Shoes and boots.", true, 15, "root", 0.05f, 0.15f, "set", 1 },
  { "skirt", "Skirt / loincloth: Pelvis ↔ Thighs", "Skirts, loincloths, coat tails: Add from the hip down, so the cloth follows each leg softly and stays shared in the middle.", true, 13, "root", 0.15f, 0.35f, "add", 0.6f },
  { "sleeve", "Wide sleeve / pauldron: Chest ↔ Upper arm", "Puffy sleeves and big shoulder pads: they follow the arm but keep some chest.", true, 10, "root", 0.11f, 0.4f, "add", 0.7f },
};
static float along(float u, float z) {
  if (S.grad == "root") return smoothstep01((u + z) / (2 * z));
  if (S.grad == "tip") return 1 - smoothstep01((u - 1 + z) / (2 * z));
  if (S.grad == "both") return smoothstep01((u + z) / (2 * z)) * (1 - smoothstep01((u - 1 + z) / (2 * z)));
  return 1;
}
static float across(float r) { if (S.grad == "radial") return 1 - smoothstep01(r); if (S.grad == "linear") return std::max(0.f, 1 - r); if (S.grad == "flat") return 1; return 1 - smoothstep01((r - 0.75f) / 0.25f); }
static void usePreset(const Preset& p) {
  Roles r; if (!roles(r)) { A.toast(tr("Joint presets need a human template"), true); return; }
  int slot = p.role == 0 ? r.head : p.role == 1 ? r.chest : p.role == 2 ? r.pelvis : r.L[p.role - 10];
  if (slot < 0) { A.toast(tr("This template has no such bone"), true); return; }
  S.grad = p.grad; S.cap = p.cap; S.zone = p.zone; S.apply = p.apply; S.amount = p.amount; S.both = p.side; S.preset = p.id;
  selectBone(slot);
}
static void addInside() {
  if (S.bone < 0) return; std::vector<int> bones{ S.bone }; if (S.both) { int m = mirrorSlot(S.bone); if (m >= 0) bones.push_back(m); }
  S.stroke.clear(); int n = 0;
  for (int bone : bones) {
    int cnt = 0; V3 a{}, b{}; for (auto& g : S.segs) if (g.slot == bone) { if (!cnt) a = g.a; b = b + g.b; cnt++; } if (!cnt) continue; b = b / (float)cnt;
    V3 ab = b - a; float L = len(ab); if (L < 1e-9f) L = 1e-9f; V3 dir = ab / L; const float R = S.cap * H(), z = std::max(0.02f, S.zone); auto fam = family(bone);
    for (size_t pi = 0; pi < A.placed.parts.size(); pi++) {
      size_t lo = (size_t)-1, hi = 0; auto& P = A.placed.parts[pi].pos; auto& W = A.weights[pi];
      for (size_t v = 0; v < P.size(); v++) {
        V3 q = P[v] - a; float ul = dot(q, dir), tt = clampf(ul, 0, L); float d = len(q - dir * tt); if (d > R) continue;
        bool mine = false; for (int k = 0; k < 4; k++) if (W.w[v * 4 + k] > 0 && fam.count(W.b[v * 4 + k])) { mine = true; break; } if (!mine) continue;
        float target = S.amount * along(ul / L, z) * across(d / R), cur = weightOf((int)pi, v, bone);
        if (S.apply == "add" ? target <= cur + 1e-3f : std::fabs(target - cur) < 1e-3f) continue;
        remember((int)pi, v); if (setWeight((int)pi, v, bone, target < 0.01f ? 0 : target > 0.99f ? 1 : target)) { n++; lo = std::min(lo, v); hi = std::max(hi, v); }
      }
      flush((int)pi, lo, hi);
    }
  }
  end(); S.stat = T("{n} vertices changed", { {"n", fmtNum(n)} }); A.toast(n ? S.stat : tr("Nothing to change inside the radius"));
}

// ---------------------------------------------------------------- copy / mirror one bone (left <-> right)
static float centreX() { return A.T && A.T->hasHuman ? A.fit.pal[A.T->human.hips][12] : A.tb.center.x; }
static std::string boneName(int slot) { std::string n = A.T->namesA[slot - nP()]; size_t sp = n.find(' '); return sp == std::string::npos ? n : n.substr(sp + 1); }
static void copyBone(bool quiet) {
  if (S.bone < 0) return;
  S.clip.assign(A.weights.size(), {}); for (size_t pi = 0; pi < A.weights.size(); pi++) { auto& c = S.clip[pi]; c.resize(A.placed.parts[pi].nv()); for (size_t v = 0; v < c.size(); v++) c[v] = weightOf((int)pi, v, S.bone); }
  float mx = 0; int cnt = 0; for (auto& g : S.segs) if (g.slot == S.bone) { mx += (g.a.x + g.b.x) / 2; cnt++; } mx = cnt ? mx / cnt : centreX();
  S.clipBone = S.bone; S.clipSide = std::fabs(mx - centreX()) > 0.01f * H() ? (mx > centreX() ? 1 : -1) : 0; S.clipName = boneName(S.bone);
  if (!quiet) A.toast(T("Copied: {name}", { {"name", S.clipName} }));
}
// mirroring runs on a worker thread: with half a million vertices the search took long enough on a phone for Android
// to report "not responding". The worker only reads (positions, weights, the copied bone) and lists the changes; the
// main thread applies them (undo, GPU upload) in wpTick(). Painting waits while it runs.
static void pasteMirrored() {
  if (S.clipBone < 0) { A.toast(tr("Copy a bone first"), true); return; }
  if (MJ.running || A.busy) return;
  int dst = S.clipSide ? mirrorSlot(S.clipBone) : S.clipBone; if (dst < 0) { A.toast(tr("This bone has no partner on the other side"), true); return; }
  const float cx = centreX(), tol = 0.025f * H(), eps = 0.002f * H(); const int srcSide = S.clipSide ? S.clipSide : 1;
  MJ.sets.clear(); MJ.miss = 0; MJ.dst = dst; MJ.done = false; MJ.running = true; MJ.t0 = A.now();
  { std::lock_guard<std::mutex> l(A.mu); A.busyLabel = tr("⇄ Mirror to the other side"); A.busyStep.clear(); A.busyT0 = A.now(); } A.busy = true;
  MJ.th = std::thread([cx, tol, eps, srcSide, dst]() {
    // nearest mirror vertex: a sorted cell array (small cells), searched ring by ring around the mirrored point; the
    // search stops as soon as no unvisited ring can hold a closer vertex (a symmetric mesh: usually the first ring).
    // Dense models (500k+ vertices) put thousands of vertices in a large cell, which made a fixed 27-cell search slow.
    const float cell = tol / 6; const int R = 6;
    auto ci = [&](float a) { return (int)std::floor(a / cell); };
    auto kk = [](int x, int y, int z) { return (uint64_t)(x + 1048576) << 42 | (uint64_t)(y + 1048576) << 21 | (uint64_t)(z + 1048576); };
    struct E { uint64_t k; int pi; u32 v; }; std::vector<E> es;
    for (size_t pi = 0; pi < A.placed.parts.size(); pi++) { auto& P = A.placed.parts[pi].pos; for (size_t v = 0; v < P.size(); v++) if ((P[v].x - cx) * srcSide > -eps) es.push_back({ kk(ci(P[v].x), ci(P[v].y), ci(P[v].z)), (int)pi, (u32)v }); }   // the source side only
    std::sort(es.begin(), es.end(), [](const E& a, const E& b) { return a.k < b.k; });
    std::unordered_map<uint64_t, std::pair<u32, u32>> cells; cells.reserve(es.size() / 4 + 16);   // cell -> its run in es
    for (u32 i = 0; i < es.size();) { u32 j = i; while (j < es.size() && es[j].k == es[i].k) j++; cells[es[i].k] = { i, j }; i = j; }
    for (size_t pi = 0; pi < A.placed.parts.size(); pi++) {
      auto& P = A.placed.parts[pi].pos;
      for (size_t v = 0; v < P.size(); v++) {
        V3 p = P[v]; if ((p.x - cx) * srcSide > -eps) continue;
        V3 m{ 2 * cx - p.x, p.y, p.z }; const int x0 = ci(m.x), y0 = ci(m.y), z0 = ci(m.z); float bd = tol * tol; int bpi = -1; u32 bv = 0;
        for (int r = 0; r <= R; r++) {
          for (int dz = -r; dz <= r; dz++) for (int dy = -r; dy <= r; dy++) for (int dx = -r; dx <= r; dx++) {
            if (std::max(std::abs(dx), std::max(std::abs(dy), std::abs(dz))) != r) continue;   // the shell of ring r only
            auto c = cells.find(kk(x0 + dx, y0 + dy, z0 + dz)); if (c == cells.end()) continue;
            for (u32 i = c->second.first; i < c->second.second; i++) { const E& e = es[i]; V3 d = A.placed.parts[e.pi].pos[e.v] - m; float d2 = dot(d, d); if (d2 < bd) { bd = d2; bpi = e.pi; bv = e.v; } }
          }
          if (bpi >= 0 && bd <= (r * cell) * (r * cell)) break;   // everything further out is at least r cells away
        }
        float cur = weightOf((int)pi, v, dst);
        if (bpi < 0) { if (cur > 0) MJ.miss++; continue; }
        float ws = S.clip[bpi][bv]; if (std::fabs(ws - cur) < 1e-3f) continue;
        MJ.sets.emplace_back((int)pi, (u32)v, ws < 0.01f ? 0.f : ws > 0.99f ? 1.f : ws);
      }
    }
    MJ.done = true;
  });
}
bool wpBusy() { return MJ.running; }
void wpTick() {   // main thread, every frame: apply a finished mirror
  if (!MJ.running || !MJ.done) return;
  MJ.th.join(); MJ.running = false; A.busy = false;
  S.stroke.clear(); int n = 0; std::vector<std::pair<size_t, size_t>> range(A.placed.parts.size(), { (size_t)-1, 0 });
  for (auto& [pi, v, ws] : MJ.sets) { remember(pi, v); if (setWeight(pi, v, MJ.dst, ws)) { n++; range[pi].first = std::min(range[pi].first, (size_t)v); range[pi].second = std::max(range[pi].second, (size_t)v); } }
  for (size_t pi = 0; pi < range.size(); pi++) flush((int)pi, range[pi].first, range[pi].second);
  end(); if (MJ.dst != S.bone) selectBone(MJ.dst);
  S.stat = T("Mirrored {from} → {to}: {n} vertices", { {"from", S.clipName}, {"to", boneName(MJ.dst)}, {"n", fmtNum(n)} }) + (MJ.miss ? std::string(" · ") + T("{n} without a mirror vertex (asymmetric model)", { {"n", fmtNum(MJ.miss)} }) : "");
  A.toast(S.stat); MJ.sets.clear(); MJ.sets.shrink_to_fit();
}

// ---------------------------------------------------------------- state changes
void wpReset() {
  S.on = false; S.tpose = false; S.bone = -1; S.undo.clear(); S.redo.clear(); S.stroke.clear(); S.clip.clear(); S.clipBone = -1; S.posedFor.clear(); S.stat.clear(); S.cam2Framed = false;
  cols.clear();
  if (A.rigged && A.T) {
    S.segs = segments(*A.T, A.fit, H());
    std::map<int, int> cnt; for (auto& w : A.weights) for (size_t i = 0; i < w.b.size(); i++) if (w.w[i] > 0) cnt[w.b[i]]++;
    int best = -1, bc = -1; for (auto& [s, c] : cnt) if (s >= nP() && c > bc) { bc = c; best = s; } S.bone = best;
  } else S.segs.clear();
}
static void setOn(bool on) {
  if (on && !A.rigged) return;
  S.on = on; if (on) A.playing = A.playing && !S.tpose; recolourAll();
  if (!on && !A.boneColours) for (auto& m : A.meshes) m.dropColors();
}

// ---------------------------------------------------------------- the panel (section 5)
static bool slider(const char* label, float* v, float lo, float hi, const char* hint = nullptr) {
  ImGui::TextUnformatted(label); ImGui::SameLine(px(110)); ImGui::SetNextItemWidth(-1); ImGui::PushID(label);
  bool r = ImGui::SliderFloat("##s", v, lo, hi, "%.0f%%", 0); ImGui::PopID();
  (void)hint; return r;
}
void wpPanel() {
  if (!A.rigged) { Hint(tr("Rig the model first (step 4). Then fix here which areas each bone moves.")); return; }
  Hint(tr("Pick a bone: the model shows its influence (blue = none, red = full). Paint to correct areas a bone moves by mistake. Works in any pose: pause a motion where it looks wrong."));
  if (S.on ? Primary(tr("🖌 Stop painting")) : Primary(tr("🖌 Paint weights"))) setOn(!S.on);
  if (A.touch) { Flow(tr("✋ View only")); if (Toggle(tr("✋ View only"), S.navOnly)) S.navOnly = !S.navOnly; }
  ImGui::SameLine(); ImGui::BeginDisabled(S.undo.empty()); if (ImGui::Button("↶")) undo(false); ImGui::EndDisabled();
  ImGui::SameLine(); ImGui::BeginDisabled(S.redo.empty()); if (ImGui::Button("↷")) undo(true); ImGui::EndDisabled();
  // phones / tablets: the pose check is a small map in the corner of the 3D view; the desktop shows it in the right panel
  if (ImGui::Checkbox(A.layout != 0 ? tr("T-Pose (pose check map)") : tr("T-Pose (split view)"), &S.tpose)) { S.posedFor.clear(); S.cam2Framed = false; }
  Hint(A.layout != 0 ? tr("paint in the T-pose; the map in the top-left corner of the 3D view shows the same model in motion, with its textures, to check the result (drag the map to turn it)") : tr("paint in the T-pose; the right panel shows the same model in motion, with its textures, to check the result"));
  const int np = nP();
  std::string cur = S.bone >= np ? A.T->namesA[S.bone - np] : "-";
  ImGui::TextUnformatted(tr("Bone")); ImGui::SameLine(px(110)); ImGui::SetNextItemWidth(-1);
  if (ImGui::BeginCombo("##bone", cur.c_str())) { for (size_t j = 0; j < A.T->namesA.size(); j++) if (ImGui::Selectable(A.T->namesA[j].c_str(), S.bone == np + (int)j)) selectBone(np + (int)j); ImGui::EndCombo(); }
  Hint(A.touch ? tr("or tap a bone name on the model") : tr("or Ctrl+click the model"));
  ImGui::Checkbox(tr("Bone names"), &S.labels);
  if (ImGui::Button(tr("📋 Copy"))) copyBone(false); Flow(tr("📥 Paste mirrored"));
  if (ImGui::Button(tr("📥 Paste mirrored"))) pasteMirrored(); Flow(tr("⇄ Mirror to the other side"));
  if (Primary(tr("⇄ Mirror to the other side"))) { copyBone(true); pasteMirrored(); }
  if (S.clipBone >= 0) ImGui::TextDisabled("%s", T("Copied: {name}", { {"name", S.clipName} }).c_str());
  static const char* MODES[][2] = { { "add", "Add" }, { "sub", "Subtract" }, { "smooth", "Smooth" }, { "clean", "Clean" } };
  for (int i = 0; i < 4; i++) { if (i) Flow(tr(MODES[i][1])); if (Toggle(tr(MODES[i][1]), S.mode == MODES[i][0])) S.mode = MODES[i][0]; }
  if (Toggle(tr("Surface"), !S.through)) S.through = false; Flow(tr("Through (folds)")); if (Toggle(tr("Through (folds)"), S.through)) S.through = true;
  Hint(S.through ? tr("Through: the brush paints every layer under it (inner folds, armpits, under a skirt). Lock the bones you do not want to touch.") : tr("Surface: the brush paints the surface you touch."));
  float rad = S.radius * 100, str = S.strength * 100;
  ImGui::TextUnformatted(tr("Brush size")); ImGui::SameLine(px(110)); ImGui::SetNextItemWidth(-1);
  if (ImGui::SliderFloat("##rad", &rad, 0.2f, 15, "%.1f%%", ImGuiSliderFlags_Logarithmic)) S.radius = rad / 100;   // logarithmic: fine steps for small brushes
  Hint(A.touch ? tr("percent of the model height") : tr("[ and ] change it"));
  if (slider(tr("Strength"), &str, 5, 100)) S.strength = str / 100;
  { ImVec2 p = ImGui::GetCursorScreenPos(); float w = ImGui::GetContentRegionAvail().x; ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int i = 0; i < 24; i++) { float c0[3], c1[3]; heatCol(i / 24.f, c0); heatCol((i + 1) / 24.f, c1); dl->AddRectFilledMultiColor(ImVec2(p.x + w * i / 24, p.y), ImVec2(p.x + w * (i + 1) / 24, p.y + ImGui::GetTextLineHeight()), ImColor(c0[0], c0[1], c0[2]), ImColor(c1[0], c1[1], c1[2]), ImColor(c1[0], c1[1], c1[2]), ImColor(c0[0], c0[1], c0[2])); }
    dl->AddText(ImVec2(p.x + px(4), p.y), IM_COL32_WHITE, "0"); dl->AddText(ImVec2(p.x + w / 2 - ImGui::CalcTextSize(tr("influence")).x / 2, p.y), IM_COL32_WHITE, tr("influence")); dl->AddText(ImVec2(p.x + w - px(12), p.y), IM_COL32_WHITE, "1"); ImGui::Dummy(ImVec2(w, ImGui::GetTextLineHeight() + px(2))); }
  // 🔒 locks: the areas of locked bones are never painted (dimmed in the view)
  ImGui::Separator(); ImGui::TextUnformatted(tr("🔒 Lock bones")); Hint(tr("The areas of locked bones are protected from the brush (shown dimmed). Lock everything except the bone you paint, then paint freely."));
  if (ImGui::Button(tr("🔒 Lock all except this bone"))) wpLockOthers(); Flow(tr("🔓 Unlock all")); if (ImGui::Button(tr("🔓 Unlock all"))) wpUnlockAll();
  { bool first = true; for (size_t j = 0; j < A.T->namesA.size(); j++) { const int slot = nP() + (int)j; if (slot == S.bone) continue; const bool lk = S.locked.count(slot);
      std::string nm = A.T->namesA[j]; size_t sp = nm.find(' '); if (sp != std::string::npos) nm = nm.substr(sp + 1); nm = (lk ? "🔒 " : "") + nm;
      if (!first) Flow(nm.c_str()); first = false; ImGui::PushID(slot); if (Toggle(nm.c_str(), lk)) { if (lk) S.locked.erase(slot); else S.locked.insert(slot); recolourAll(); } ImGui::PopID(); } }
  ImGui::Separator();
  Hint(tr("Bone radius: everything outside the capsule is removed from this bone."));
  float cap = S.cap * 100; if (slider(tr("Bone radius"), &cap, 1, 40)) S.cap = cap / 100;
  ImGui::Checkbox(tr("Show capsule"), &S.showCap);
  if (ImGui::Button(tr("✂ Remove outside radius"))) limitToRadius(); Flow(tr("✨ Smart clean (all bones)"));
  if (ImGui::Button(tr("✨ Smart clean (all bones)"))) smartClean();
  ImGui::Separator();
  ImGui::TextUnformatted(tr("Add inside the radius"));
  const Preset* pr = nullptr; for (auto& p : PRESETS) if (S.preset == p.id) pr = &p;
  ImGui::SetNextItemWidth(-1);
  if (ImGui::BeginCombo("##preset", pr ? tr(pr->name) : tr("— choose a joint —"))) { for (auto& p : PRESETS) if (ImGui::Selectable(tr(p.name), pr == &p)) usePreset(p); ImGui::EndCombo(); }
  if (pr) { ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.85f, 0.45f, 1)); ImGui::TextWrapped("%s%s", tr(pr->tip), pr->side ? (std::string(" ") + tr("(left and right together)")).c_str() : ""); ImGui::PopStyleColor(); }
  const Grad* g = &GRADS[0]; for (auto& x : GRADS) if (S.grad == x.id) g = &x;
  ImGui::SetNextItemWidth(-1);
  if (ImGui::BeginCombo("##grad", tr(g->label))) { for (auto& x : GRADS) if (ImGui::Selectable(tr(x.label), g == &x)) { S.grad = x.id; S.preset.clear(); } ImGui::EndCombo(); }
  Hint(std::string(tr("Good for: ")) + tr(g->tip));
  { ImVec2 p = ImGui::GetCursorScreenPos(); float w = ImGui::GetContentRegionAvail().x; ImDrawList* dl = ImGui::GetWindowDrawList(); const int N = 40;
    for (int i = 0; i < N; i++) { float u = -0.5f + 2.f * i / N, v = along(u, std::max(0.02f, S.zone)) * ((S.grad == "radial" || S.grad == "linear") && (u < 0 || u > 1) ? 0.f : 1.f); float c[3]; heatCol(v, c); dl->AddRectFilled(ImVec2(p.x + w * i / N, p.y), ImVec2(p.x + w * (i + 1) / N + 1, p.y + ImGui::GetTextLineHeight()), ImColor(c[0], c[1], c[2])); }
    dl->AddText(ImVec2(p.x + px(3), p.y), IM_COL32_WHITE, "A"); dl->AddText(ImVec2(p.x + w / 2 - px(4), p.y), IM_COL32_WHITE, "B"); dl->AddText(ImVec2(p.x + w - px(10), p.y), IM_COL32_WHITE, "C"); ImGui::Dummy(ImVec2(w, ImGui::GetTextLineHeight() + px(2))); }
  float zone = S.zone * 100, amt = S.amount * 100;
  if (slider(tr("Joint zone"), &zone, 5, 60)) S.zone = zone / 100;
  if (slider(tr("Amount"), &amt, 10, 100)) S.amount = amt / 100;
  bool set = S.apply == "set"; if (ImGui::RadioButton(tr("Set: the gradient replaces the weights inside"), set)) S.apply = "set"; if (ImGui::RadioButton(tr("Add: only raises, never lowers"), !set)) S.apply = "add";
  ImGui::Checkbox(tr("Both sides"), &S.both);
  if (Primary(tr("➕ Add inside radius"))) addInside();
  Hint(A.touch ? tr("One finger paints. Two fingers: pinch = zoom, drag = pan. Drag the axis gizmo to turn the view.") : tr("Left-drag paints. Middle-drag turns the view, Shift+middle-drag pans, the wheel zooms. Ctrl+Z undoes."));
  if (!S.stat.empty()) ImGui::TextDisabled("%s", S.stat.c_str());
}

// ---------------------------------------------------------------- the pose-check view (T-pose split)
void wpSecondPanel(float width) {
  if (!wpMainShowsBind()) { S.rw = 0; return; }
  ImGui::TextUnformatted(tr("Pose check")); ImGui::SameLine(); ImGui::TextDisabled("%s", A.motion ? (g_lang == Lang::ID && !A.motion->labelId.empty() ? A.motion->labelId : A.motion->label).c_str() : tr("no motion: pick one in the library or a Rig test button"));
  if (A.hasAnim) { Flow(tr("⏯ Play / pause")); if (ImGui::SmallButton(tr("⏯ Play / pause"))) A.playing = !A.playing; }
  ImVec2 p = ImGui::GetCursorScreenPos(); float h = A.layout != 0 ? std::max(px(200), ImGui::GetWindowHeight() * 0.62f) : std::max(px(240), ImGui::GetIO().DisplaySize.y * 0.42f);
  { ImRect cr = ImGui::GetCurrentWindow()->InnerClipRect; const float H = ImGui::GetIO().DisplaySize.y; S.vclip[0] = (int)cr.Min.x; S.vclip[1] = (int)(H - cr.Max.y); S.vclip[2] = (int)cr.GetWidth(); S.vclip[3] = (int)cr.GetHeight(); }
  ImGui::InvisibleButton("##pose2", ImVec2(width, h), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle | ImGuiButtonFlags_MouseButtonRight);
  S.hover2 = ImGui::IsItemHovered();
  ImGuiIO& io = ImGui::GetIO();
  if (ImGui::IsItemActive()) { ImVec2 d = io.MouseDelta; if (ImGui::IsMouseDown(ImGuiMouseButton_Right) || io.KeyShift) S.cam2.pan(d.x, d.y); else S.cam2.orbit(d.x, d.y); }
  if (S.hover2 && io.MouseWheel != 0) S.cam2.dolly(io.MouseWheel > 0 ? 0.9f : 1.1f);
  S.rx = p.x; S.ry = io.DisplaySize.y - p.y - h; S.rw = width; S.rh = h;
}
void wpDrawSecond() {
  if (!wpMainShowsBind() || S.rw < 20) return;
  { const int x0 = std::max((int)S.rx, S.vclip[0]), y0 = std::max((int)S.ry, S.vclip[1]), x1 = std::min((int)(S.rx + S.rw), S.vclip[0] + S.vclip[2]), y1 = std::min((int)(S.ry + S.rh), S.vclip[1] + S.vclip[3]); if (x1 - x0 < 4 || y1 - y0 < 4) return; }   // scrolled out of sight: nothing to draw
  S.cam2.w = (int)S.rw; S.cam2.h = (int)S.rh;
  if (!S.cam2Framed) { V3 c = A.tb.center; if (A.hasAnim && !A.anim.frames.empty()) c.y += A.anim.frames[0].posY; S.cam2.frame(toView(c), std::max(0.2f, len(A.tb.size)) * 1.2f); S.cam2.lookAxis(2, false); S.cam2Framed = true; }
  const auto pal = currentPalette();
  if (!A.touch) {   // desktop: drawn straight into the window (it may be multisampled: no blit from a texture)
    A.R.beginFrame((int)S.rx, (int)S.ry, (int)S.rw, (int)S.rh, S.cam2, 0.043f, 0.059f, 0.078f, S.vclip);
    A.R.drawGrid(4, 40);
    auto skin = skinOf(pal);
    A.R.slot = 1; for (auto& m : A.meshes) A.R.drawMesh(m, &skin, false); A.R.slot = 0;   // its own skinned buffers
    A.R.endClip(); return;
  }
  // touch screens: the map keeps its picture in a texture and draws the model again only when the picture changes (the
  // pose, its camera, its size, the weights), at most ~12 times a second. Turning the main view no longer pays for it.
  static GLuint fbo = 0, tex = 0, depth = 0; static int fw = 0, fh = 0; static uint64_t lastKey = 0; static double lastT = -1;
  const int w = (int)S.rw, h = (int)S.rh;
  uint64_t key = 1469598103934665603ull; auto mix = [&](const void* p, size_t n) { auto b = (const unsigned char*)p; for (size_t i = 0; i < n; i++) { key ^= b[i]; key *= 1099511628211ull; } };
  if (!pal.empty()) mix(pal.data(), pal.size() * sizeof(M4));
  const M4 vp = S.cam2.viewProj(); mix(&vp, sizeof vp); mix(&g_skinVer, sizeof g_skinVer); mix(&w, sizeof w); mix(&h, sizeof h); const size_t nm = A.meshes.size(); mix(&nm, sizeof nm);
  GLint prev = 0; glGetIntegerv(0x8CA6 /* GL_FRAMEBUFFER_BINDING */, &prev);
  bool redraw = key != lastKey && (A.now() - lastT > 0.08 || lastT < 0);
  if (fw != w || fh != h) {
    if (!fbo) { glGenFramebuffers(1, &fbo); glGenTextures(1, &tex); glGenRenderbuffers(1, &depth); }
    glBindTexture(GL_TEXTURE_2D, tex); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindRenderbuffer(GL_RENDERBUFFER, depth); glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    fw = w; fh = h; redraw = true;
  }
  if (redraw) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    A.R.beginFrame(0, 0, w, h, S.cam2, 0.043f, 0.059f, 0.078f);
    A.R.drawGrid(4, 40);
    auto skin = skinOf(pal);
    A.R.slot = 1; for (auto& m : A.meshes) A.R.drawMesh(m, &skin, false); A.R.slot = 0;
    lastKey = key; lastT = A.now();
  }
  // the picture onto the target, cut to the visible part of its frame
  glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)prev);
  const int x0 = std::max((int)S.rx, S.vclip[0]), y0 = std::max((int)S.ry, S.vclip[1]), x1 = std::min((int)S.rx + w, S.vclip[0] + S.vclip[2]), y1 = std::min((int)S.ry + h, S.vclip[1] + S.vclip[3]);
  glEnable(GL_SCISSOR_TEST); glScissor(x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0));
  glBlitFramebuffer(0, 0, w, h, (int)S.rx, (int)S.ry, (int)S.rx + w, (int)S.ry + h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  glDisable(GL_SCISSOR_TEST); glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev);
}
// the floating tool bar of the phone layouts (main.cpp)
void wpSetPaint(bool on) { if (S.on != on) setOn(on); }
bool& wpNavOnly() { return S.navOnly; }
bool& wpThrough() { return S.through; }
void wpLockOthers() { S.locked.clear(); for (size_t j = 0; j < A.T->namesA.size(); j++) if (nP() + (int)j != S.bone) S.locked.insert(nP() + (int)j); recolourAll(); A.toast(tr("🔒 Only this bone can be painted")); }
void wpUnlockAll() { S.locked.clear(); recolourAll(); }
int wpLockedCount() { return (int)S.locked.size(); }
bool wpPainting() { return S.on; }
void wpUndoRedo(bool redo) { undo(redo); }
bool wpCanUndo(bool redo) { return redo ? !S.redo.empty() : !S.undo.empty(); }

// ---------------------------------------------------------------- automation (tests): comma separated actions, results appended to `log`
void wpAuto(const std::string& actions, const std::string& log) {
  std::string out; auto say = [&](const std::string& s) { out += s + "\n"; };
  auto checksum = [&]() { double s = 0; size_t bad = 0, n = 0; for (auto& W : A.weights) for (size_t v = 0; v < W.w.size() / 4; v++) { float t = 0; for (int k = 0; k < 4; k++) { t += W.w[v * 4 + k]; s += W.w[v * 4 + k] * (W.b[v * 4 + k] + 1); } n++; if (std::fabs(t - 1) > 1e-3f) bad++; } return strf("checksum %.3f, weights not summing to 1: %zu/%zu", s, bad, n); };
  size_t i = 0;
  while (i <= actions.size()) {
    size_t j = actions.find(',', i); if (j == std::string::npos) j = actions.size();
    std::string a = actions.substr(i, j - i), k = a.substr(0, a.find('=')), v = a.find('=') == std::string::npos ? "" : a.substr(a.find('=') + 1); i = j + 1;
    if (k == "on") setOn(true); else if (k == "tpose") { S.tpose = true; S.posedFor.clear(); }
    else if (k == "bone") { const int j = std::atoi(v.c_str()); if (j >= 0 && j < (int)A.T->namesA.size()) selectBone(nP() + j); else say("bone " + v + ": no such angle bone (0.." + std::to_string(A.T->namesA.size() - 1) + ")"); }
    else if (k == "cap") S.cap = (float)std::atof(v.c_str());
    else if (k == "preset") { for (auto& p : PRESETS) if (v == p.id) usePreset(p); say("preset " + v + ": bone " + A.T->namesA[S.bone - nP()] + ", grad " + S.grad); }
    else if (k == "addinside") { addInside(); say("add inside: " + S.stat); }
    else if (k == "limit") { limitToRadius(); say("limit: " + S.stat); }
    else if (k == "smartclean") { smartClean(); say("smart clean: " + S.stat); }
    else if (k == "mirror") { copyBone(true); const double t0 = A.now(); pasteMirrored(); if (MJ.running) { while (!MJ.done) std::this_thread::sleep_for(std::chrono::milliseconds(5)); wpTick(); } say("mirror: " + S.stat + strf(" (%.0f ms)", (A.now() - t0) * 1000)); }   // (the test waits for the worker)
    else if (k == "undo") { undo(false); say("undo"); }
    else if (k == "sum") say(checksum());
    else if (k == "lockothers") { wpLockOthers(); say("locked " + std::to_string(S.locked.size())); }
    else if (k == "unlock") wpUnlockAll();
    else if (k == "through") S.through = v != "0";
    else if (k == "brush") { V3 c = transOf(A.fit.pal[std::atoi(v.c_str())]); ensurePosed(); S.stroke.clear(); V3 f = norm(fromView(A.cam.target - A.cam.eye())); dab(c, c - f, f); say("brush at joint " + v + ": " + std::to_string(end()) + " vertices"); }
  }
  appendFile(log, out);
}
// ---------------------------------------------------------------- session: the settings of the weight paint (the weights are saved by the session)
Json wpJson() {
  Json j = Json::object(); j.set("on", S.on); j.set("tpose", S.tpose); j.set("bone", S.bone); j.set("mode", S.mode); j.set("radius", (double)S.radius); j.set("strength", (double)S.strength); j.set("through", S.through); { Json lk = Json::array(); for (int s : S.locked) lk.push(s); j.set("locked", lk); }
  j.set("cap", (double)S.cap); j.set("showCap", S.showCap); j.set("labels", S.labels); j.set("grad", S.grad); j.set("zone", (double)S.zone); j.set("amount", (double)S.amount); j.set("apply", S.apply); j.set("both", S.both); j.set("preset", S.preset);
  return j;
}
void wpApply(const Json& j) {
  if (!A.rigged || j.kind != Json::Obj) return;
  S.mode = j["mode"].str(S.mode); S.radius = (float)j["radius"].num(S.radius); S.strength = (float)j["strength"].num(S.strength); S.through = j["through"].boolean(false); S.locked.clear(); for (auto& s : j["locked"].a) S.locked.insert((int)s.num()); S.cap = (float)j["cap"].num(S.cap);
  S.showCap = j["showCap"].boolean(S.showCap); S.labels = j["labels"].boolean(S.labels); S.grad = j["grad"].str(S.grad); S.zone = (float)j["zone"].num(S.zone); S.amount = (float)j["amount"].num(S.amount);
  S.apply = j["apply"].str(S.apply); S.both = j["both"].boolean(S.both); S.preset = j["preset"].str(S.preset);
  if (j["bone"].num(-1) >= 0) S.bone = (int)j["bone"].num();
  S.tpose = j["tpose"].boolean(false); S.posedFor.clear();
  setOn(j["on"].boolean(false));
}