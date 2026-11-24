// auto-rig
#include "autorig.h"
#include "i18n.h"
#include <cstring>
#include <unordered_map>
#include <unordered_set>

Bounds bounds(const std::vector<V3>& pts) {
  Bounds b; b.min = { 1e30f, 1e30f, 1e30f }; b.max = { -1e30f, -1e30f, -1e30f };
  for (auto& p : pts) for (int k = 0; k < 3; k++) { at(b.min, k) = std::min(get(b.min, k), get(p, k)); at(b.max, k) = std::max(get(b.max, k), get(p, k)); }
  if (pts.empty()) b.min = b.max = {};
  b.size = b.max - b.min; b.center = (b.max + b.min) * 0.5f; return b;
}
Bounds bounds(const std::vector<Part>& parts) {
  Bounds b; b.min = { 1e30f, 1e30f, 1e30f }; b.max = { -1e30f, -1e30f, -1e30f }; bool any = false;
  for (auto& p : parts) for (auto& v : p.pos) { any = true; for (int k = 0; k < 3; k++) { at(b.min, k) = std::min(get(b.min, k), get(v, k)); at(b.max, k) = std::max(get(b.max, k), get(v, k)); } }
  if (!any) b.min = b.max = {};
  b.size = b.max - b.min; b.center = (b.max + b.min) * 0.5f; return b;
}

// ---------------------------------------------------------------- template
static bool humanMap(const Skel& s, HumanMap& H) {
  if (s.p.size() < 14 || s.a.size() < 15) return false;
  auto hasP = [&](int i, int x) { auto c = childList(s.p[i].child); return std::find(c.begin(), c.end(), x) != c.end(); };
  auto hasA = [&](int i, int x) { auto c = childList(s.a[i].child); return std::find(c.begin(), c.end(), x) != c.end(); };
  bool ok = hasP(0, 0) && hasP(0, 7) && hasA(0, 1) && hasA(0, 4) && hasP(1, 1) && hasA(1, 2) && hasP(2, 2) && hasA(2, 3) && hasP(3, 3)
    && hasP(4, 4) && hasA(4, 5) && hasP(5, 5) && hasA(5, 6) && hasP(6, 6) && hasA(7, 7) && hasA(7, 8) && hasA(7, 11) && hasP(7, 8)
    && hasP(8, 9) && hasA(9, 9) && hasP(9, 10) && hasA(10, 10) && hasP(10, 11) && hasP(11, 12) && hasA(12, 12) && hasP(12, 13) && hasA(13, 13) && hasP(13, 14);
  if (!ok) return false;
  Side a{ 1, 2, 3, 8, 9, 10 }, b{ 4, 5, 6, 11, 12, 13 };
  bool leftIsA = s.p[1].x >= 0;
  H.hips = 0; H.neck = 7; H.L = leftIsA ? a : b; H.R = leftIsA ? b : a;
  return true;
}
void boneNames(Template& T) {
  const int nP = (int)T.skel.p.size(), nA = (int)T.skel.a.size();
  T.namesP.resize(nP); T.namesA.resize(nA);
  for (int i = 0; i < nP; i++) T.namesP[i] = "P" + std::to_string(i);
  for (int j = 0; j < nA; j++) T.namesA[j] = "A" + std::to_string(j);
  if (!T.hasHuman) return;
  const HumanMap& H = T.human;
  T.namesP[H.hips] = std::string("P0 ") + ::T("Hips"); T.namesP[H.neck] = "P" + std::to_string(H.neck) + " " + ::T("Neck");
  for (auto [s, nm] : { std::pair<const Side*, const char*>{ &H.L, ::T("Left") }, { &H.R, ::T("Right") } }) {
    auto n = [&](const char* k) { return ::T(k, { {"side", nm} }); };
    T.namesP[s->hip] = "P" + std::to_string(s->hip) + " " + n("{side} thigh"); T.namesP[s->knee] = "P" + std::to_string(s->knee) + " " + n("{side} knee"); T.namesP[s->ankle] = "P" + std::to_string(s->ankle) + " " + n("{side} ankle");
    T.namesP[s->shoulder] = "P" + std::to_string(s->shoulder) + " " + n("{side} shoulder"); T.namesP[s->elbow] = "P" + std::to_string(s->elbow) + " " + n("{side} elbow"); T.namesP[s->wrist] = "P" + std::to_string(s->wrist) + " " + n("{side} wrist");
  }
  std::map<int, std::string> an = { {0, ::T("Pelvis")}, {7, ::T("Chest")}, {8, ::T("Head")} };
  const char* first = H.L.hip == 1 ? ::T("Left") : ::T("Right"); const char* second = H.L.hip == 1 ? ::T("Right") : ::T("Left");
  auto limb = [&](const char* k, const char* side) { return ::T(k, { {"side", side} }); };
  an[1] = limb("{side} upper leg", first); an[2] = limb("{side} lower leg", first); an[3] = limb("{side} foot", first);
  an[4] = limb("{side} upper leg", second); an[5] = limb("{side} lower leg", second); an[6] = limb("{side} foot", second);
  an[9] = limb("{side} upper arm", first); an[10] = limb("{side} forearm", first); an[11] = limb("{side} hand", first);
  an[12] = limb("{side} upper arm", second); an[13] = limb("{side} forearm", second); an[14] = limb("{side} hand", second);
  for (auto& [j, n] : an) if (j < nA) T.namesA[j] = "A" + std::to_string(j) + " " + n;
}
static void parents(const Skel& s, std::vector<int>& ofA, std::vector<int>& ofP) {
  const int nP = (int)s.p.size(), nA = (int)s.a.size(); ofA.assign(nA, -1); ofP.assign(nP, -1);
  for (int i = 0; i < nP; i++) for (int j : childList(s.p[i].child)) if (j < nA && ofA[j] < 0) ofA[j] = i;
  for (int j = 0; j < nA; j++) for (int i : childList(s.a[j].child)) if (i < nP && ofP[i] < 0) ofP[i] = j;
}
static std::vector<int> mirrorPairs(const Template& T) {
  const int n = (int)T.joints.size(); std::vector<int> m(n, -1);
  if (T.hasHuman) { const HumanMap& H = T.human; const int L[6] = { H.L.hip, H.L.knee, H.L.ankle, H.L.shoulder, H.L.elbow, H.L.wrist }, R[6] = { H.R.hip, H.R.knee, H.R.ankle, H.R.shoulder, H.R.elbow, H.R.wrist }; for (int k = 0; k < 6; k++) { m[L[k]] = R[k]; m[R[k]] = L[k]; } return m; }
  std::vector<int> depth(n, 0);
  for (int i = 0; i < n; i++) { int d = 0, j = i; while (d < 64) { int a = T.ofP[j]; if (a < 0) break; int p = T.ofA[a]; if (p < 0) break; j = p; d++; } depth[i] = d; }
  const float cx = T.center.x, tol = std::max(1e-4f, (T.size.y ? T.size.y : 1) * 0.04f);
  std::vector<int> best(n, -1);
  for (int i = 0; i < n; i++) {
    const V3& Ji = T.joints[i]; if (std::fabs(Ji.x - cx) < tol * 0.25f) continue;
    int bj = -1; float bd = tol;
    for (int j = 0; j < n; j++) {
      const V3& Jj = T.joints[j];
      if (j == i || depth[j] != depth[i] || (Jj.x - cx > 0) == (Ji.x - cx > 0)) continue;
      float d = len(V3{ Jj.x - (2 * cx - Ji.x), Jj.y - Ji.y, Jj.z - Ji.z }); if (d < bd) { bd = d; bj = j; }
    }
    best[i] = bj;
  }
  for (int i = 0; i < n; i++) if (best[i] >= 0 && best[best[i]] == i) m[i] = best[i];
  return m;
}
Template templateFrom(const TemplateData& d, const std::string& shownName) {
  Template T; T.id = d.row.id; T.name = shownName; T.kind = d.row.grp; T.skel = d.skel; T.suggested = d.motions;
  T.restPal = buildPalette(T.skel, nullptr, 0);
  for (size_t i = 0; i < T.skel.p.size(); i++) T.joints.push_back(transOf(T.restPal[i]));
  Bounds b;
  if (d.hasBox) { b.min = { d.box[0], d.box[1], d.box[2] }; b.max = { d.box[3], d.box[4], d.box[5] }; b.size = b.max - b.min; b.center = (b.max + b.min) * 0.5f; }
  else b = bounds(T.joints);
  Bounds jb = bounds(T.joints);
  T.min = b.min; T.max = b.max; T.size = b.size; T.center = b.center; T.jcenter = jb.center;
  T.hasHuman = humanMap(T.skel, T.human);
  boneNames(T); parents(T.skel, T.ofA, T.ofP); T.mirror = mirrorPairs(T);
  return T;
}

// ---------------------------------------------------------------- placement
static float feetForward(const std::vector<Part>& parts) {
  Bounds b = bounds(parts); const float H = b.size.y ? b.size.y : 1;
  double fz = 0, sz = 0; int fn = 0, sn = 0; float fmax = -1e30f, smax = -1e30f, fmin = 1e30f, smin = 1e30f;
  for (auto& p : parts) for (auto& v : p.pos) {
    float t = (v.y - b.min.y) / H, z = v.z;
    if (t < 0.04f) { fz += z; fn++; fmax = std::max(fmax, z); fmin = std::min(fmin, z); }
    else if (t > 0.12f && t < 0.25f) { sz += z; sn++; smax = std::max(smax, z); smin = std::min(smin, z); }
  }
  if (!fn || !sn) return 0;
  float front = smin - fmin, back = fmax - smax;
  float v = (back - front) + (float)(fz / fn - sz / sn) * 0.5f;
  return std::fabs(v) < H * 0.01f ? 0 : v;
}
Placed placeParts(const std::vector<Part>& raw, const Template* T, const Place& pl) {
  auto make = [&](float ry) {
    const float cy = std::cos(ry * 3.14159265f / 180), sy = std::sin(ry * 3.14159265f / 180), cx = std::cos(pl.rotX * 3.14159265f / 180), sx = std::sin(pl.rotX * 3.14159265f / 180);
    auto rot = [&](V3 v) { float x1 = v.x * cy + v.z * sy, z1 = -v.x * sy + v.z * cy; return V3{ x1, v.y * cx - z1 * sx, v.y * sx + z1 * cx }; };
    std::vector<Part> parts = raw;
    for (auto& p : parts) { for (auto& v : p.pos) v = rot(v); for (auto& n : p.nor) n = rot(n); }
    return parts;
  };
  Placed out; out.parts = make(pl.rotY);
  if (pl.autoFace && T && T->hasHuman && feetForward(out.parts) > 0) { out.parts = make(pl.rotY + 180); out.flipped = true; }
  Bounds b = bounds(out.parts);
  const float s = pl.autoScale && T ? T->size.y / (b.size.y ? b.size.y : 1) : pl.scale;
  V3 c0 = T ? T->jcenter : V3{}; const float floor = T ? T->min.y : 0;
  for (auto& p : out.parts) for (auto& v : p.pos) {
    v = { c0.x + (v.x - b.center.x) * s, floor + (v.y - b.min.y) * s, c0.z + (v.z - b.center.z) * s };
    if (pl.hasOffset) v = v + pl.offset;
  }
  out.scale = s; return out;
}

// ---------------------------------------------------------------- markers
const std::vector<MarkerDef> HUMAN_MARKERS = {
  { "chin", "Chin", 0xffd34d, nullptr, -1 }, { "wristL", "Left wrist", 0x4dd2ff, "wristR", -1 }, { "wristR", "Right wrist", 0xff6b9a, "wristL", -1 },
  { "elbowL", "Left elbow", 0x4dd2ff, "elbowR", -1 }, { "elbowR", "Right elbow", 0xff6b9a, "elbowL", -1 }, { "kneeL", "Left knee", 0x4dd2ff, "kneeR", -1 },
  { "kneeR", "Right knee", 0xff6b9a, "kneeL", -1 }, { "groin", "Groin", 0x7dff7a, nullptr, -1 },
};
const std::vector<MarkerDef> HUMAN_EXTRA = {
  { "root", "Spine root", 0x7dff7a, nullptr, 0 }, { "shoulderL", "Left shoulder", 0x4dd2ff, "shoulderR", 1 }, { "shoulderR", "Right shoulder", 0xff6b9a, "shoulderL", 2 },
  { "hipL", "Left hip", 0x4dd2ff, "hipR", 3 }, { "hipR", "Right hip", 0xff6b9a, "hipL", 4 }, { "ankleL", "Left ankle", 0x4dd2ff, "ankleR", 5 }, { "ankleR", "Right ankle", 0xff6b9a, "ankleL", 6 },
};
int extraJoint(const HumanMap& H, const std::string& id) {
  if (id == "root") return H.hips; if (id == "shoulderL") return H.L.shoulder; if (id == "shoulderR") return H.R.shoulder;
  if (id == "hipL") return H.L.hip; if (id == "hipR") return H.R.hip; if (id == "ankleL") return H.L.ankle; if (id == "ankleR") return H.R.ankle;
  return -1;
}
Markers guessMarkers(const std::vector<Part>& parts, const Bounds& tb) {
  const float H = tb.size.y, cx = tb.center.x, cz = tb.center.z, y0 = tb.min.y; auto Y = [&](float f) { return y0 + H * f; };
  auto each = [&](const std::function<void(float, float)>& fn) { for (auto& p : parts) for (auto& v : p.pos) fn(v.x, v.y); };
  bool hasL = false, hasR = false; float tipL[2], tipR[2];
  each([&](float x, float y) { if (y > Y(0.4f) && y < Y(0.97f)) { if (!hasL || x > tipL[0]) { tipL[0] = x; tipL[1] = y; hasL = true; } if (!hasR || x < tipR[0]) { tipR[0] = x; tipR[1] = y; hasR = true; } } });
  float sh = 0.11f * H;
  struct Arm { bool ok = false; float tip[2], ys, xs, xsh; float at(float x) const { float d = tip[0] - xs; return ys + (tip[1] - ys) * (x - xs) / (d ? d : 1e-9f); } };
  auto arm = [&](bool has, const float* tip, float s) {
    Arm a; if (!has || std::fabs(tip[0] - cx) < sh * 2.2f) return a;
    float A = cx + s * sh * 1.6f, B = cx + s * sh * 2.3f, lo = std::min(A, B), hi = std::max(A, B);
    double sy = 0; int n = 0; each([&](float x, float y) { if (x >= lo && x <= hi && y > Y(0.4f)) { sy += y; n++; } });
    if (!n) return a;
    a.ok = true; a.tip[0] = tip[0]; a.tip[1] = tip[1]; a.ys = (float)(sy / n); a.xs = (lo + hi) / 2; a.xsh = cx + s * sh; return a;
  };
  Arm aL = arm(hasL, tipL, 1), aR = arm(hasR, tipR, -1);
  float shSum = 0; int shN = 0; for (const Arm* a : { &aL, &aR }) if (a->ok) { shSum += a->at(a->xsh); shN++; }
  const float sFrac = std::min(0.9f, std::max(0.55f, shN ? (shSum / shN - y0) / H : 0.81f));
  sh = 0.135f * sFrac * H;
  auto P = [&](float f) { return y0 + sFrac * H * f; };
  const float kneeY = P(0.34f), band = 0.03f * sFrac * H;
  double kL[2] = {}, kR[2] = {};
  each([&](float x, float y) { if (std::fabs(y - kneeY) < band) { if (x > cx) { kL[0] += x; kL[1]++; } else { kR[0] += x; kR[1]++; } } });
  Markers out; out["chin"] = { cx, std::min(Y(0.95f), P(1.06f)), cz }; out["groin"] = { cx, P(0.57f), cz };
  for (int side = 0; side < 2; side++) {
    const Arm& a = side ? aR : aL; const float s = side ? -1.f : 1.f; const bool has0 = side ? hasR : hasL; const float* tip0 = side ? tipR : tipL;
    float S[2] = { cx + s * sh, a.ok ? a.at(cx + s * sh) : P(1) };
    float tp[2]; if (a.ok) { tp[0] = a.tip[0]; tp[1] = a.tip[1]; } else if (has0 && std::fabs(tip0[0] - cx) > sh * 1.5f) { tp[0] = tip0[0]; tp[1] = tip0[1]; } else { tp[0] = cx + s * 0.42f * H; tp[1] = P(0.98f); }
    float d[2] = { S[0] - tp[0], S[1] - tp[1] }, l = std::hypot(d[0], d[1]); if (!l) l = 1;
    float back = std::min(0.08f * sFrac * H, 0.25f * l), wr[2] = { tp[0] + d[0] / l * back, tp[1] + d[1] / l * back };
    std::string sd = side ? "R" : "L";
    out["wrist" + sd] = { wr[0], wr[1], cz }; out["elbow" + sd] = { (wr[0] + S[0]) / 2, (wr[1] + S[1]) / 2, cz };
    const double* k = side ? kR : kL; out["knee" + sd] = { k[1] ? (float)(k[0] / k[1]) : cx + s * 0.07f * sFrac * H, kneeY, cz };
  }
  const float ankY = y0 + 0.045f * H; double anL[2] = {}, anR[2] = {};
  each([&](float x, float y) { if (std::fabs(y - ankY) < 0.015f * H) { if (x > cx) { anL[0] += x; anL[1]++; } else { anR[0] += x; anR[1]++; } } });
  if (anL[1]) out["ankleL"] = { (float)(anL[0] / anL[1]), ankY, cz };
  if (anR[1]) out["ankleR"] = { (float)(anR[0] / anR[1]), ankY, cz };
  const float r = 0.04f * H;
  for (auto& [k, m] : out) {
    std::vector<float> zs;
    for (auto& p : parts) for (auto& v : p.pos) if (std::fabs(v.x - m.x) < r && std::fabs(v.y - m.y) < r) zs.push_back(v.z);
    if (!zs.empty()) { std::nth_element(zs.begin(), zs.begin() + zs.size() / 2, zs.end()); m.z = zs[zs.size() / 2]; }
  }
  return out;
}

// ---------------------------------------------------------------- joints
// thin-plate spline through n 2D control points
static std::function<void(float, float, float&, float&)> tps2(const std::vector<std::array<float, 2>>& src, const std::vector<std::array<float, 2>>& dst) {
  const int n = (int)src.size(), N = n + 3; auto U = [](double r) { return r > 1e-12 ? r * r * std::log(r) : 0.0; };
  std::vector<std::vector<double>> A(N, std::vector<double>(N, 0)), B(N, std::vector<double>(2, 0));
  for (int i = 0; i < n; i++) {
    for (int j = 0; j < n; j++) A[i][j] = U(std::hypot(src[i][0] - src[j][0], src[i][1] - src[j][1]));
    A[i][n] = A[n][i] = 1; A[i][n + 1] = A[n + 1][i] = src[i][0]; A[i][n + 2] = A[n + 2][i] = src[i][1];
    B[i] = { dst[i][0], dst[i][1] };
  }
  for (int c = 0; c < N; c++) {
    int p = c; for (int r = c + 1; r < N; r++) if (std::fabs(A[r][c]) > std::fabs(A[p][c])) p = r;
    std::swap(A[c], A[p]); std::swap(B[c], B[p]);
    double d = A[c][c] ? A[c][c] : 1e-12;
    for (int r = 0; r < N; r++) { if (r == c) continue; double f = A[r][c] / d; if (!f) continue; for (int k = c; k < N; k++) A[r][k] -= f * A[c][k]; for (int k = 0; k < 2; k++) B[r][k] -= f * B[c][k]; }
  }
  std::vector<std::array<double, 2>> W(N); for (int r = 0; r < N; r++) { double d = A[r][r] ? A[r][r] : 1e-12; W[r] = { B[r][0] / d, B[r][1] / d }; }
  return [W, src, n, U](float x, float y, float& ox, float& oy) {
    double o0 = W[n][0] + W[n + 1][0] * x + W[n + 2][0] * y, o1 = W[n][1] + W[n + 1][1] * x + W[n + 2][1] * y;
    for (int i = 0; i < n; i++) { double u = U(std::hypot(x - src[i][0], y - src[i][1])); o0 += W[i][0] * u; o1 += W[i][1] * u; }
    ox = (float)o0; oy = (float)o1;
  };
}
static Markers templateMarkers(const Template& T) {
  const HumanMap& H = T.human; auto& J = T.joints; Markers m;
  V3 hL = J[H.L.hip], hR = J[H.R.hip], k = J[H.L.knee];
  m["chin"] = J[H.neck]; m["wristL"] = J[H.L.wrist]; m["wristR"] = J[H.R.wrist]; m["elbowL"] = J[H.L.elbow]; m["elbowR"] = J[H.R.elbow]; m["kneeL"] = J[H.L.knee]; m["kneeR"] = J[H.R.knee];
  m["groin"] = { (hL.x + hR.x) / 2, hL.y - 0.25f * (hL.y - k.y), (hL.z + hR.z) / 2 };
  return m;
}
static std::vector<V3> fillJoints(const Template& T, const std::vector<V3>& J, const std::vector<char>& known, float scale) {
  if (std::all_of(known.begin(), known.end(), [](char c) { return c; })) return J;
  Fit f = fitBind(T, J, &known, scale);
  std::vector<V3> out(T.joints.size());
  for (size_t i = 0; i < out.size(); i++) out[i] = known[i] ? J[i] : transOf(f.pal[i]);
  return out;
}
std::vector<V3> fitHuman(const Template& T, const Markers& markers, const Bounds& tb, const DepthProbe* probe, std::string& err) {
  if (!T.hasHuman) { err = ::T("This template is not a humanoid skeleton"); return {}; }
  Markers tm = templateMarkers(T), M = markers;
  std::vector<std::string> ids; for (auto& m : HUMAN_MARKERS) if (markers.count(m.id)) ids.push_back(m.id);
  if (ids.size() < 5) { err = ::T("Place at least 5 markers (all 8 give the best result)"); return {}; }
  const float sy = tb.size.y / (T.size.y ? T.size.y : 1);
  if (ids.size() < HUMAN_MARKERS.size()) {
    std::vector<std::array<float, 2>> src, dst; float zs = 0, zd = 0;
    for (auto& id : ids) { src.push_back({ tm[id].x, tm[id].y }); dst.push_back({ markers.at(id).x, markers.at(id).y }); zs += tm[id].z; zd += markers.at(id).z; }
    auto f = tps2(src, dst); const float zoff = zd / ids.size() - zs / ids.size() * sy;
    for (auto& m : HUMAN_MARKERS) if (!M.count(m.id)) { V3 t = tm[m.id]; float x, y; f(t.x, t.y, x, y); M[m.id] = { x, y, t.z * sy + zoff }; }
  }
  const HumanMap& H = T.human; auto& TJ = T.joints;
  std::vector<V3> J(TJ.size()); std::vector<char> known(TJ.size(), 0);
  auto setJ = [&](int i, V3 v) { J[i] = v; known[i] = 1; };
  setJ(H.neck, M["chin"]); setJ(H.L.elbow, M["elbowL"]); setJ(H.R.elbow, M["elbowR"]); setJ(H.L.wrist, M["wristL"]); setJ(H.R.wrist, M["wristR"]); setJ(H.L.knee, M["kneeL"]); setJ(H.R.knee, M["kneeR"]);
  V3 gT = tm["groin"], nT = TJ[H.neck], torsoT = nT - gT, torsoN = M["chin"] - M["groin"];
  float t = std::fabs(torsoT.y) > 1e-6f ? (TJ[H.hips].y - gT.y) / torsoT.y : 0;
  float st = len(torsoT) > 1e-6f ? len(torsoN) / len(torsoT) : sy;
  setJ(H.hips, M["groin"] + torsoN * t + (TJ[H.hips] - (gT + torsoT * t)) * st);
  float kwT = std::fabs(TJ[H.L.knee].x - TJ[H.R.knee].x), kwN = std::fabs(M["kneeL"].x - M["kneeR"].x), wr = kwT > 1e-6f ? kwN / kwT : sy;
  float legT = gT.y - (TJ[H.L.knee].y + TJ[H.R.knee].y) / 2, legN = M["groin"].y - (M["kneeL"].y + M["kneeR"].y) / 2, lr = std::fabs(legT) > 1e-6f ? legN / legT : sy;
  for (const Side* s : { &H.L, &H.R }) { V3 d = TJ[s->hip] - gT; setJ(s->hip, M["groin"] + V3{ d.x * wr, d.y * lr, d.z * sy }); }
  for (const Side* s : { &H.L, &H.R }) setJ(s->shoulder, J[H.neck] + (TJ[s->shoulder] - nT) * st);
  for (const Side* s : { &H.L, &H.R }) {
    V3 tk = TJ[s->knee], ta = TJ[s->ankle]; float lT = tk.y - T.min.y, lN = J[s->knee].y - tb.min.y, r = lT > 1e-6f ? lN / lT : sy;
    setJ(s->ankle, { J[s->knee].x + (ta.x - tk.x) * r, tb.min.y + (ta.y - T.min.y) * r, J[s->knee].z + (ta.z - tk.z) * r });
  }
  for (auto& x : HUMAN_EXTRA) { auto it = markers.find(x.id); if (it != markers.end()) setJ(extraJoint(H, x.id), it->second); }
  if (probe) for (size_t i = 0; i < J.size(); i++) if (known[i]) J[i].z = (*probe)(J[i].x, J[i].y, J[i].z);
  return fillJoints(T, J, known, sy);
}
std::vector<V3> fitBox(const Template& T, const Bounds& tb) {
  V3 s; for (int k = 0; k < 3; k++) at(s, k) = get(T.size, k) > 1e-6f ? get(tb.size, k) / get(T.size, k) : 1;
  std::vector<V3> out; for (auto& p : T.joints) out.push_back({ tb.center.x + (p.x - T.center.x) * s.x, tb.min.y + (p.y - T.min.y) * s.y, tb.center.z + (p.z - T.center.z) * s.z });
  return out;
}
// Depth probe: all mesh crossings of the line through (x, y) along Z; the middle of the section nearest to zEst
DepthProbe depthProbe(const std::vector<Part>& parts) {
  struct Tri { V3 a, b, c; };
  auto tris = std::make_shared<std::vector<Tri>>();
  for (auto& p : parts) for (size_t t = 0; t + 2 < p.index.size(); t += 3) tris->push_back({ p.pos[p.index[t]], p.pos[p.index[t + 1]], p.pos[p.index[t + 2]] });
  Bounds b = bounds(parts); const int G = 96; const float cw = std::max(1e-6f, b.size.x / G), ch = std::max(1e-6f, b.size.y / G);
  auto grid = std::make_shared<std::vector<std::vector<u32>>>(G * G);
  for (u32 i = 0; i < tris->size(); i++) {
    auto& t = (*tris)[i];
    int x0 = clampf((std::min({ t.a.x, t.b.x, t.c.x }) - b.min.x) / cw, 0, G - 1), x1 = clampf((std::max({ t.a.x, t.b.x, t.c.x }) - b.min.x) / cw, 0, G - 1);
    int y0 = clampf((std::min({ t.a.y, t.b.y, t.c.y }) - b.min.y) / ch, 0, G - 1), y1 = clampf((std::max({ t.a.y, t.b.y, t.c.y }) - b.min.y) / ch, 0, G - 1);
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) (*grid)[y * G + x].push_back(i);
  }
  return [tris, grid, b, cw, ch, G](float x, float y, float zEst) -> float {
    int gx = (int)clampf((x - b.min.x) / cw, 0, G - 1), gy = (int)clampf((y - b.min.y) / ch, 0, G - 1);
    std::vector<float> zs;
    for (u32 i : (*grid)[gy * G + gx]) {
      auto& t = (*tris)[i];
      float d = (t.b.y - t.c.y) * (t.a.x - t.c.x) + (t.c.x - t.b.x) * (t.a.y - t.c.y); if (std::fabs(d) < 1e-14f) continue;
      float l1 = ((t.b.y - t.c.y) * (x - t.c.x) + (t.c.x - t.b.x) * (y - t.c.y)) / d, l2 = ((t.c.y - t.a.y) * (x - t.c.x) + (t.a.x - t.c.x) * (y - t.c.y)) / d, l3 = 1 - l1 - l2;
      if (l1 < 0 || l2 < 0 || l3 < 0) continue;
      zs.push_back(l1 * t.a.z + l2 * t.b.z + l3 * t.c.z);
    }
    if (zs.empty()) return zEst;
    std::sort(zs.begin(), zs.end()); if (zs.size() == 1) return zs[0];
    float best = zEst, bd = 1e30f;
    for (size_t i = 0; i + 1 < zs.size(); i++) { float m = (zs[i] + zs[i + 1]) / 2; if (zs[i + 1] - zs[i] < 1e-5f) continue; float dd = std::fabs(m - zEst) + (i % 2 ? 1e-3f : 0); if (dd < bd) { bd = dd; best = m; } }
    return best;
  };
}
std::vector<V3> centreDepth(const std::vector<V3>& J, const DepthProbe& probe) { std::vector<V3> o = J; for (auto& p : o) p.z = probe(p.x, p.y, p.z); return o; }

// ---------------------------------------------------------------- bind pose
static M3 qmat(float w, float x, float y, float z) {
  M3 Q = { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), 2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w), 2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y) };
  return tr3(Q);
}
static M3 arc(V3 a, V3 b) {
  float c = dot(a, b); V3 k = cross(a, b); float s = len(k);
  if (s < 1e-9f) { if (c > 0) return I3(); k = std::fabs(a.x) < 0.9f ? V3{ 0, -a.z, a.y } : V3{ -a.z, 0, a.x }; k = norm(k); return qmat(0, k.x, k.y, k.z); }
  k = k / s; float th = std::atan2(s, c), hh = th / 2, sh = std::sin(hh);
  return qmat(std::cos(hh), k.x * sh, k.y * sh, k.z * sh);
}
static M3 horn(const std::vector<V3>& as, const std::vector<V3>& bs, const std::vector<float>& ws) {
  double S[9] = {};
  for (size_t i = 0; i < as.size(); i++) for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) S[r * 3 + c] += ws[i] * get(as[i], r) * get(bs[i], c);
  double xx = S[0], xy = S[1], xz = S[2], yx = S[3], yy = S[4], yz = S[5], zx = S[6], zy = S[7], zz = S[8];
  double A[4][4] = { { xx + yy + zz, yz - zy, zx - xz, xy - yx }, { yz - zy, xx - yy - zz, xy + yx, zx + xz }, { zx - xz, xy + yx, -xx + yy - zz, yz + zy }, { xy - yx, zx + xz, yz + zy, -xx - yy + zz } };
  double V[4][4] = { {1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1} };
  for (int sweep = 0; sweep < 50; sweep++) {
    double off = 0; for (int p = 0; p < 4; p++) for (int q = p + 1; q < 4; q++) off += A[p][q] * A[p][q];
    if (off < 1e-20) break;
    for (int p = 0; p < 4; p++) for (int q = p + 1; q < 4; q++) {
      if (std::fabs(A[p][q]) < 1e-15) continue;
      double th = (A[q][q] - A[p][p]) / (2 * A[p][q]), t = (th >= 0 ? 1 : -1) / (std::fabs(th) + std::sqrt(th * th + 1)), c = 1 / std::sqrt(t * t + 1), s = t * c;
      for (int k = 0; k < 4; k++) { double akp = A[k][p], akq = A[k][q]; A[k][p] = c * akp - s * akq; A[k][q] = s * akp + c * akq; }
      for (int k = 0; k < 4; k++) { double apk = A[p][k], aqk = A[q][k]; A[p][k] = c * apk - s * aqk; A[q][k] = s * apk + c * aqk; }
      for (int k = 0; k < 4; k++) { double vkp = V[k][p], vkq = V[k][q]; V[k][p] = c * vkp - s * vkq; V[k][q] = s * vkp + c * vkq; }
    }
  }
  int bi = 0; for (int i = 1; i < 4; i++) if (A[i][i] > A[bi][bi]) bi = i;
  double q[4] = { V[0][bi], V[1][bi], V[2][bi], V[3][bi] }, l = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]); if (!l) l = 1;
  return qmat((float)(q[0] / l), (float)(q[1] / l), (float)(q[2] / l), (float)(q[3] / l));
}
Fit fitBind(const Template& T, const std::vector<V3>& J0, const std::vector<char>* known, float scale) {
  const Skel& s = T.skel; const int nP = (int)s.p.size(), nA = (int)s.a.size();
  std::vector<V3> J = J0; std::vector<char> K = known ? *known : std::vector<char>(J.size(), 1);
  if (J.size() < (size_t)nP) { J.resize(nP); K.resize(nP, 0); }
  if (!K[0]) { J[0] = T.joints[0]; K[0] = 1; }
  Fit f; f.skel = s; f.mats.assign(16 * nA, 0);
  for (int j = 0; j < nA; j++) { f.mats[j * 16] = f.mats[j * 16 + 5] = f.mats[j * 16 + 10] = f.mats[j * 16 + 15] = 1; }
  std::vector<char> seenP(nP, 0), seenA(nA, 0);
  std::function<void(int, const M3&)> visitP; std::function<void(int, const M3&, V3)> visitA;
  visitP = [&](int i, const M3& R) { if (seenP[i]) return; seenP[i] = 1; for (int j : childList(s.p[i].child)) if (j < nA) visitA(j, R, J[i]); };
  visitA = [&](int j, const M3& Rp, V3 pos) {
    if (seenA[j]) return; seenA[j] = 1;
    std::vector<int> kids; for (int c : childList(s.a[j].child)) if (c < nP && !seenP[c]) kids.push_back(c);
    std::vector<V3> as, bs; std::vector<float> ws; std::vector<char> hasW; std::vector<V3> world;
    for (int c : kids) {
      V3 a{ s.p[c].x, s.p[c].y, s.p[c].z };
      if (!K[c]) { world.push_back({}); hasW.push_back(0); continue; }
      V3 bw = J[c] - pos; world.push_back(bw); hasW.push_back(1);
      if (len(a) < 1e-7f || len(bw) < 1e-7f) continue;
      as.push_back(norm(a)); bs.push_back(norm(vm3(bw, tr3(Rp)))); ws.push_back(std::max(len(a), 1e-4f));
    }
    M3 R = I3();
    if (as.size() == 1) R = arc(as[0], bs[0]);
    else if (as.size() > 1) {
      float spread = 1; for (auto& a : as) for (auto& b : as) spread = std::min(spread, dot(a, b));
      if (spread > 0.995f) { V3 sa{}, sb{}; for (auto& a : as) sa = sa + a; for (auto& b : bs) sb = sb + b; R = arc(norm(sa), norm(sb)); }
      else R = horn(as, bs, ws);
    }
    const float m[16] = { R[0], R[1], R[2], 0, R[3], R[4], R[5], 0, R[6], R[7], R[8], 0, 0, 0, 0, 1 }; std::memcpy(&f.mats[j * 16], m, 64);
    M3 Ra = mm3(R, Rp);
    for (size_t k = 0; k < kids.size(); k++) {
      int c = kids[k]; V3 l;
      if (hasW[k]) l = vm3(world[k], tr3(Ra));
      else { l = V3{ s.p[c].x, s.p[c].y, s.p[c].z } * scale; V3 w = vm3(l, Ra); J[c] = pos + w; K[c] = 1; }
      f.skel.p[c].x = l.x; f.skel.p[c].y = l.y; f.skel.p[c].z = l.z; visitP(c, Ra);
    }
  };
  f.skel.p[0].x = J[0].x; f.skel.p[0].y = J[0].y; f.skel.p[0].z = J[0].z;
  visitP(0, I3());
  f.pal = buildPalette(f.skel, f.mats.data(), f.mats.size());
  return f;
}

// ---------------------------------------------------------------- skinning
std::vector<Segment> segments(const Template& T, const Fit& fit, float scale) {
  const Skel& s = T.skel; const int nP = (int)s.p.size(), nA = (int)s.a.size(); auto& pal = fit.pal;
  std::vector<Segment> segs;
  for (int j = 0; j < nA; j++) {
    V3 a = transOf(pal[nP + j]); std::vector<int> kids; for (int c : childList(s.a[j].child)) if (c < nP) kids.push_back(c);
    int pj = T.ofA[j], parent = pj >= 0 ? T.ofP[pj] : -1;
    for (int c : kids) segs.push_back({ nP + j, j, parent, a, transOf(pal[c]), {}, 0 });
    if (kids.empty()) {
      int gp = parent >= 0 ? T.ofA[parent] : -1;
      V3 dir = gp >= 0 ? a - transOf(pal[gp]) : V3{ 0, 0.1f * scale, 0 }; if (len(dir) < 1e-6f) dir = { 0, 0.1f * scale, 0 };
      Segment g{ nP + j, j, parent, a, a + dir * 0.8f, {}, 0 }; g.leaf = true; segs.push_back(g);
    }
  }
  for (auto& g : segs) { g.len = len(g.b - g.a); g.dir = g.len > 1e-9f ? (g.b - g.a) / g.len : V3{ 0, 1, 0 }; }
  return segs;
}
float segDist(V3 p, const Segment& s, V3* qo) {
  V3 ab = s.b - s.a, ap = p - s.a; float l2 = dot(ab, ab);
  float t = l2 > 1e-12f ? clampf(dot(ap, ab) / l2, 0, 1) : 0; V3 q = s.a + ab * t; if (qo) *qo = q; return len(p - q);
}
namespace {
struct Weld { std::vector<int> id; int n = 0; std::vector<std::vector<int>> nb; };
Weld weld(const Part& p) {
  struct K3 { long long x, y, z; bool operator==(const K3& o) const { return x == o.x && y == o.y && z == o.z; } };
  struct H3 { size_t operator()(const K3& k) const { return (size_t)(k.x * 73856093LL ^ k.y * 19349663LL ^ k.z * 83492791LL); } };
  Weld w; w.id.resize(p.nv()); std::unordered_map<K3, int, H3> key; key.reserve(p.nv());
  auto q = [](float v) { return (long long)std::llround(v * 1e5); };
  for (size_t v = 0; v < p.nv(); v++) {
    K3 k{ q(p.pos[v].x), q(p.pos[v].y), q(p.pos[v].z) };
    auto it = key.find(k);
    if (it == key.end()) it = key.emplace(k, w.n++).first;
    w.id[v] = it->second;
  }
  std::vector<std::unordered_set<int>> nb(w.n);
  for (size_t t = 0; t + 2 < p.index.size(); t += 3) {
    int a = w.id[p.index[t]], b = w.id[p.index[t + 1]], c = w.id[p.index[t + 2]];
    if (a != b) { nb[a].insert(b); nb[b].insert(a); } if (b != c) { nb[b].insert(c); nb[c].insert(b); } if (a != c) { nb[a].insert(c); nb[c].insert(a); }
  }
  w.nb.resize(w.n); for (int i = 0; i < w.n; i++) w.nb[i].assign(nb[i].begin(), nb[i].end());
  return w;
}
void cleanup(const Part& p, std::vector<u16>& slot, int iterations, const Weld& W) {
  std::vector<int> ws(W.n, -1);
  for (size_t v = 0; v < p.nv(); v++) if (ws[W.id[v]] < 0) ws[W.id[v]] = slot[v];
  std::vector<int> comp(W.n, -1);
  for (int s = 0; s < W.n; s++) {
    if (comp[s] >= 0) continue;
    std::vector<int> stack{ s }, members; comp[s] = 1;
    while (!stack.empty()) { int a = stack.back(); stack.pop_back(); members.push_back(a); for (int b : W.nb[a]) if (comp[b] < 0) { comp[b] = 1; stack.push_back(b); } }
    if ((double)members.size() < std::max(8.0, W.n * 0.015)) {
      std::map<int, int> cnt; for (int m : members) cnt[ws[m]]++;
      int top = -1, tc = -1; for (auto& [k, c] : cnt) if (c > tc) { tc = c; top = k; }
      for (int m : members) ws[m] = top;
    }
  }
  for (int it = 0; it < iterations; it++) {
    std::vector<int> next = ws;
    for (int a = 0; a < W.n; a++) {
      if (W.nb[a].size() < 2) continue;
      std::map<int, int> cnt; for (int b : W.nb[a]) cnt[ws[b]]++;
      int own = cnt.count(ws[a]) ? cnt[ws[a]] : 0, top = ws[a], tc = own;
      for (auto& [k, c] : cnt) if (c > tc) { top = k; tc = c; }
      if (own * 3 < (int)W.nb[a].size() && tc * 2 > (int)W.nb[a].size()) next[a] = top;
    }
    ws = next;
  }
  for (size_t v = 0; v < p.nv(); v++) slot[v] = (u16)ws[W.id[v]];
}
}
std::vector<std::vector<u16>> skinSlots(const Template& T, const Fit& fit, const std::vector<Part>& parts, int smooth, float scale) {
  auto segs = segments(T, fit, T.size.y * scale); const float height = T.size.y * scale ? T.size.y * scale : 1;
  std::vector<std::vector<u16>> out;
  for (auto& p : parts) {
    std::vector<u16> slot(p.nv());
    for (size_t v = 0; v < p.nv(); v++) {
      V3 x = p.pos[v], n = p.nor[v]; int best = segs.empty() ? 0 : segs[0].slot; float bd = 1e30f;
      for (auto& s : segs) {
        V3 q; float d = segDist(x, s, &q);
        float dt = d > 1e-9f ? dot(x - q, n) / d : 0;
        float cost = d * (1 + 0.6f * std::max(0.f, -dt)) * (s.leaf ? 1.08f : 1);
        if (s.parent >= 0) { float u = dot(x - s.a, s.dir); if (u < 0) cost *= 1 + 3 * std::min(1.f, -u / (0.08f * height)); }
        if (cost < bd) { bd = cost; best = s.slot; }
      }
      slot[v] = (u16)best;
    }
    Weld W = weld(p); cleanup(p, slot, smooth, W);
    out.push_back(std::move(slot));
  }
  return out;
}

// ---------------------------------------------------------------- smooth weights
namespace {
struct Pair { int child, parent; V3 J, dir; float len, r; };
struct Mid { int L, R; float x, sgn, r, top, bottom; };
struct Cloth {
  float H; int pelvis, chest, head, thighL, thighR, shinL, shinR, armL, armR; Segment sThigh[2], sShin[2], sArm[2];
  float hipY, kneeY, ankleY; V3 neck; float rLeg, rArm, rNeck; ClothOpts p;
};
void blendTo(Weights& W, size_t v, const std::vector<std::pair<int, float>>& target, float c) {
  std::map<int, float> m;
  for (int k = 0; k < 4; k++) { float wk = W.w[v * 4 + k]; if (wk > 0) m[W.b[v * 4 + k]] += wk * (1 - c); }
  for (auto& [s, x] : target) if (x > 0) m[s] += x * c;
  std::vector<std::pair<int, float>> top(m.begin(), m.end()); std::sort(top.begin(), top.end(), [](auto& a, auto& b) { return a.second > b.second; }); if (top.size() > 4) top.resize(4);
  float sum = 0; for (auto& t : top) sum += t.second; if (!sum) sum = 1;
  for (int k = 0; k < 4; k++) { W.b[v * 4 + k] = (u16)(k < (int)top.size() ? top[k].first : top[0].first); W.w[v * 4 + k] = k < (int)top.size() ? top[k].second / sum : 0; }
}
bool clothSetup(const Template& T, const Fit& fit, const std::vector<Part>& parts, const std::vector<std::vector<u16>>& slots, float H, Cloth& C) {
  if (!T.hasHuman) return false;
  const HumanMap& Hm = T.human; const Skel& s = T.skel; const int nP = (int)s.p.size(), nA = (int)s.a.size(); auto& pal = fit.pal;
  auto kidsP = [&](int p) { std::vector<int> o; for (int c : childList(s.p[p].child)) if (c < nA) o.push_back(c); return o; };
  auto kidsA = [&](int j) { std::vector<int> o; for (int c : childList(s.a[j].child)) if (c < nP) o.push_back(c); return o; };
  auto root = kidsP(Hm.hips); int pelvis = -1, chest = -1;
  for (int j : root) { auto k = kidsA(j); if (pelvis < 0 && std::any_of(k.begin(), k.end(), [&](int c) { return c == Hm.L.hip || c == Hm.R.hip; })) pelvis = j; if (chest < 0 && std::find(k.begin(), k.end(), Hm.neck) != k.end()) chest = j; }
  auto kid = [&](int p) { auto k = kidsP(p); return k.empty() ? -1 : k[0]; };
  int ids[9] = { pelvis, chest, kid(Hm.neck), kid(Hm.L.hip), kid(Hm.R.hip), kid(Hm.L.knee), kid(Hm.R.knee), kid(Hm.L.shoulder), kid(Hm.R.shoulder) };
  for (int x : ids) if (x < 0) return false;
  auto seg = [&](int p, int q) { Segment g{}; g.a = transOf(pal[p]); g.b = transOf(pal[q]); return g; };
  C.H = H; C.pelvis = nP + pelvis; C.chest = nP + chest; C.head = nP + ids[2]; C.thighL = nP + ids[3]; C.thighR = nP + ids[4]; C.shinL = nP + ids[5]; C.shinR = nP + ids[6]; C.armL = nP + ids[7]; C.armR = nP + ids[8];
  C.sThigh[0] = seg(Hm.L.hip, Hm.L.knee); C.sThigh[1] = seg(Hm.R.hip, Hm.R.knee); C.sShin[0] = seg(Hm.L.knee, Hm.L.ankle); C.sShin[1] = seg(Hm.R.knee, Hm.R.ankle);
  C.sArm[0] = seg(Hm.L.shoulder, Hm.L.elbow); C.sArm[1] = seg(Hm.R.shoulder, Hm.R.elbow);
  C.hipY = (transOf(pal[Hm.L.hip]).y + transOf(pal[Hm.R.hip]).y) / 2; C.kneeY = (transOf(pal[Hm.L.knee]).y + transOf(pal[Hm.R.knee]).y) / 2;
  C.ankleY = std::min(transOf(pal[Hm.L.ankle]).y, transOf(pal[Hm.R.ankle]).y); C.neck = transOf(pal[Hm.neck]);
  std::vector<float> dl, da, dn;
  for (size_t pi = 0; pi < parts.size(); pi++) for (size_t v = 0; v < parts[pi].nv(); v += 3) {
    int sv = slots[pi][v]; V3 q = parts[pi].pos[v];
    if (sv == C.thighL) dl.push_back(segDist(q, C.sThigh[0])); else if (sv == C.thighR) dl.push_back(segDist(q, C.sThigh[1]));
    else if (sv == C.armL) da.push_back(segDist(q, C.sArm[0])); else if (sv == C.armR) da.push_back(segDist(q, C.sArm[1]));
    else if (sv == C.head && std::fabs(q.y - C.neck.y) < 0.04f * H) dn.push_back(std::hypot(q.x - C.neck.x, q.z - C.neck.z));
  }
  auto pct = [](std::vector<float>& a, float f, float lo, float hi, float def) { if (a.size() < 30) return def; std::sort(a.begin(), a.end()); return std::min(hi, std::max(lo, a[(size_t)(a.size() * f)])); };
  C.rLeg = pct(dl, 0.35f, 0.025f * H, 0.12f * H, 0.06f * H); C.rArm = pct(da, 0.35f, 0.015f * H, 0.08f * H, 0.035f * H); C.rNeck = pct(dn, 0.5f, 0.02f * H, 0.08f * H, 0.04f * H);
  return true;
}
void cloth(const Part& part, Weights& W, const Cloth& C) {
  auto ss = smoothstep01; const float H = C.H, hipTop = C.hipY + 0.06f * H; const ClothOpts& P = C.p;
  for (size_t v = 0; v < part.nv(); v++) {
    V3 q = part.pos[v]; bool low = false; int arm = -1, head = -1;
    for (int k = 0; k < 4; k++) {
      if (W.w[v * 4 + k] <= 0) continue; int s = W.b[v * 4 + k];
      if (s == C.pelvis || s == C.thighL || s == C.thighR || s == C.shinL || s == C.shinR) low = true;
      if (s == C.armL) arm = 0; else if (s == C.armR) arm = 1; if (s == C.head) head = k;
    }
    if (low && q.y < hipTop && q.y > C.ankleY) {
      float tL = segDist(q, C.sThigh[0]), tR = segDist(q, C.sThigh[1]);
      float nL = std::min(tL, segDist(q, C.sShin[0])), nR = std::min(tR, segDist(q, C.sShin[1]));
      float c = ss((std::min(nL, nR) - P.lo * C.rLeg) / (P.span * C.rLeg));
      if (c > 0) {
        float hp = ss((q.y - C.kneeY) / std::max(1e-6f, C.hipY - C.kneeY)), wp = P.pel0 + P.pel1 * hp, iL = 1 / (tL * tL + 1e-12f), iR = 1 / (tR * tR + 1e-12f), legs = 1 - wp;
        blendTo(W, v, { { C.pelvis, wp }, { C.thighL, legs * iL / (iL + iR) }, { C.thighR, legs * iR / (iL + iR) } }, c);
      }
      continue;
    }
    if (arm >= 0) {
      const Segment& sg = C.sArm[arm]; V3 ab = sg.b - sg.a; float L2 = dot(ab, ab); if (!L2) L2 = 1e-12f; float L = std::sqrt(L2);
      float u = dot(q - sg.a, ab) / L2;
      if (u < P.armU) {
        float dd = segDist(q, sg), far = ss((dd - P.armFar * C.rArm) / (P.armSpan * C.rArm)) * (1 - std::max(0.f, u) / P.armU), inward = ss(-u * L / C.rArm);
        float c = std::max(far, inward);
        if (c > 0) { float ch = 0.5f + 0.4f * inward; blendTo(W, v, { { C.chest, ch }, { arm ? C.armR : C.armL, 1 - ch } }, c); }
      }
      continue;
    }
    if (head >= 0 && std::hypot(q.x - C.neck.x, q.z - C.neck.z) < 2 * C.rNeck) {
      float wh = ss((q.y - (C.neck.y - 0.02f * H)) / (0.05f * H)), cur = W.w[v * 4 + head];
      if (cur > wh + 1e-4f) {
        std::map<int, float> m; for (int k = 0; k < 4; k++) if (W.w[v * 4 + k] > 0) m[W.b[v * 4 + k]] += W.w[v * 4 + k];
        m[C.head] = wh; m[C.chest] += cur - wh;
        blendTo(W, v, std::vector<std::pair<int, float>>(m.begin(), m.end()), 1);
      }
    }
  }
}
void diffuse(const Part& part, Weights& Wt, int passes, const Weld& W) {
  if (passes <= 0) return;
  std::vector<int> first(W.n, -1); for (size_t v = 0; v < part.nv(); v++) if (first[W.id[v]] < 0) first[W.id[v]] = (int)v;
  std::vector<u16> B(W.n * 4); std::vector<float> Wv(W.n * 4);
  for (int a = 0; a < W.n; a++) { int v = first[a]; for (int k = 0; k < 4; k++) { B[a * 4 + k] = Wt.b[v * 4 + k]; Wv[a * 4 + k] = Wt.w[v * 4 + k]; } }
  auto single = [&](int a) { return Wv[a * 4] >= 1; };
  std::map<int, float> acc;
  for (int it = 0; it < passes; it++) {
    std::vector<u16> NB = B; std::vector<float> NW = Wv;
    for (int a = 0; a < W.n; a++) {
      auto& ns = W.nb[a]; if (ns.empty()) continue;
      if (single(a)) { bool same = true; for (int c : ns) if (!single(c) || B[c * 4] != B[a * 4]) { same = false; break; } if (same) continue; }
      acc.clear();
      auto add = [&](int c, float f) { for (int k = 0; k < 4; k++) { float wk = Wv[c * 4 + k]; if (wk > 0) acc[B[c * 4 + k]] += wk * f; } };
      add(a, 1); float f = 1.f / ns.size(); for (int c : ns) add(c, f);
      std::vector<std::pair<int, float>> top(acc.begin(), acc.end()); std::sort(top.begin(), top.end(), [](auto& x, auto& y) { return x.second > y.second; }); if (top.size() > 4) top.resize(4);
      float sum = 0; for (auto& t : top) sum += t.second; if (!sum) sum = 1;
      for (int k = 0; k < 4; k++) { NB[a * 4 + k] = k < (int)top.size() ? (u16)top[k].first : 0; NW[a * 4 + k] = k < (int)top.size() ? top[k].second / sum : 0; }
    }
    B.swap(NB); Wv.swap(NW);
  }
  for (size_t v = 0; v < part.nv(); v++) { int a = W.id[v]; for (int k = 0; k < 4; k++) { Wt.b[v * 4 + k] = B[a * 4 + k]; Wt.w[v * 4 + k] = Wv[a * 4 + k]; } }
}
}
void normaliseOrder(Weights& W, size_t v) {
  int k0 = 0; for (int k = 1; k < 4; k++) if (W.w[v * 4 + k] > W.w[v * 4 + k0]) k0 = k;
  if (k0) { std::swap(W.b[v * 4], W.b[v * 4 + k0]); std::swap(W.w[v * 4], W.w[v * 4 + k0]); }
}
std::vector<Weights> rigidWeights(const std::vector<std::vector<u16>>& slots) {
  std::vector<Weights> out;
  for (auto& s : slots) { Weights w; w.b.assign(s.size() * 4, 0); w.w.assign(s.size() * 4, 0); for (size_t v = 0; v < s.size(); v++) { w.b[v * 4] = w.b[v * 4 + 1] = w.b[v * 4 + 2] = w.b[v * 4 + 3] = s[v]; w.w[v * 4] = 1; } out.push_back(std::move(w)); }
  return out;
}
std::vector<Weights> skinWeights(const Template& T, const Fit& fit, const std::vector<Part>& parts, const std::vector<std::vector<u16>>& slots, float scale, const ClothOpts& co) {
  auto segs = segments(T, fit, T.size.y * scale); const float H = T.size.y * scale ? T.size.y * scale : 1; const int nP = (int)T.skel.p.size();
  std::map<int, const Segment*> first; for (auto& g : segs) if (!first.count(g.j)) first[g.j] = &g;
  std::vector<Pair> pairs;
  for (auto& [j, g] : first) if (g->parent >= 0 && first.count(g->parent)) pairs.push_back({ nP + j, nP + g->parent, g->a, g->dir, std::min(g->len, first[g->parent]->len), 0 });
  std::vector<const Segment*> roots; for (auto& [j, g] : first) if (g->parent < 0) roots.push_back(g);
  for (size_t i = 0; i < roots.size(); i++) for (size_t k = i + 1; k < roots.size(); k++) {
    const Segment *a = roots[i], *b = roots[k]; if (len(a->a - b->a) > 0.02f * H) continue;
    const Segment* up0 = b->dir.y >= a->dir.y ? b : a; const Segment* up1 = up0 == b ? a : b;
    pairs.push_back({ nP + up0->j, nP + up1->j, up0->a, up0->dir, std::min(up0->len, up1->len), 0 });
  }
  for (auto& p : pairs) p.r = std::max(0.012f * H, std::min(0.07f * H, 0.35f * p.len));
  std::map<int, std::vector<const Pair*>> bySlot; for (auto& p : pairs) { bySlot[p.child].push_back(&p); bySlot[p.parent].push_back(&p); }
  bool hasMid = false; Mid mid{};
  if (T.hasHuman) {
    const HumanMap& Hm = T.human; auto kid = [&](int p) { for (int c : childList(T.skel.p[p].child)) if (c < (int)T.skel.a.size()) return c; return -1; };
    int thL = kid(Hm.L.hip), thR = kid(Hm.R.hip);
    if (thL >= 0 && thR >= 0) {
      V3 hl = transOf(fit.pal[Hm.L.hip]), hr = transOf(fit.pal[Hm.R.hip]), kl = transOf(fit.pal[Hm.L.knee]), kr = transOf(fit.pal[Hm.R.knee]); float half = std::fabs(hl.x - hr.x) / 2;
      if (half > 1e-6f) { hasMid = true; mid = { nP + thL, nP + thR, (hl.x + hr.x) / 2, (hl.x - hr.x) >= 0 ? 1.f : -1.f, 0.5f * half, std::max(hl.y, hr.y) + 0.25f * half, std::min(kl.y, kr.y) }; }
    }
  }
  Cloth C; bool hasCloth = co.on && clothSetup(T, fit, parts, slots, H, C); C.p = co;
  std::vector<Weights> out;
  for (size_t pi = 0; pi < parts.size(); pi++) {
    const Part& part = parts[pi]; const size_t n = part.nv(); Weights W; W.b.assign(n * 4, 0); W.w.assign(n * 4, 0); auto& sl = slots[pi];
    for (size_t v = 0; v < n; v++) {
      int s = sl[v]; W.b[v * 4] = (u16)s; W.w[v * 4] = 1;
      auto it = bySlot.find(s); if (it == bySlot.end()) continue;
      V3 x = part.pos[v]; const Pair* best = nullptr; float bd = 1e30f, bu = 0;
      for (const Pair* p : it->second) {
        V3 d = x - p->J; float u = dot(d, p->dir); if (std::fabs(u) >= p->r) continue;
        float dd = len(d); if (dd > 4 * p->r + 0.06f * H) continue;
        if (dd < bd) { bd = dd; best = p; bu = u; }
      }
      if (!best) continue;
      float wc = smoothstep01((bu + best->r) / (2 * best->r));
      W.b[v * 4] = (u16)best->child; W.w[v * 4] = wc; W.b[v * 4 + 1] = (u16)best->parent; W.w[v * 4 + 1] = 1 - wc;
    }
    if (hasMid) for (size_t v = 0; v < n; v++) {
      int s = W.b[v * 4]; if (W.w[v * 4] < 1 || (s != mid.L && s != mid.R)) continue;
      V3 x = part.pos[v]; if (x.y > mid.top || x.y < mid.bottom) continue;
      float dx = (x.x - mid.x) * mid.sgn; if (std::fabs(dx) >= mid.r) continue;
      float wl = smoothstep01((dx + mid.r) / (2 * mid.r));
      W.b[v * 4] = (u16)mid.L; W.w[v * 4] = wl; W.b[v * 4 + 1] = (u16)mid.R; W.w[v * 4 + 1] = 1 - wl;
    }
    if (hasCloth) cloth(part, W, C);
    Weld wd = weld(part); diffuse(part, W, 4, wd);
    for (size_t v = 0; v < n; v++) normaliseOrder(W, v);
    out.push_back(std::move(W));
  }
  return out;
}
std::array<float, 3> slotColor(int s) {
  float h = std::fmod(s * 0.61803f, 1.f), sat = 0.75f, l = 0.55f;
  auto hue = [](float p, float q, float t) { if (t < 0) t += 1; if (t > 1) t -= 1; if (t < 1.f / 6) return p + (q - p) * 6 * t; if (t < 0.5f) return q; if (t < 2.f / 3) return p + (q - p) * (2.f / 3 - t) * 6; return p; };
  float q = l < 0.5f ? l * (1 + sat) : l + sat - l * sat, p = 2 * l - q;
  return { hue(p, q, h + 1.f / 3), hue(p, q, h), hue(p, q, h - 1.f / 3) };
}
