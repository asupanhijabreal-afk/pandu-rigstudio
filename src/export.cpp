// Export: ZIP with GLB (glTF 2.0, skin + animation), FBX 7.4 binary (skin clusters, bind
// pose, animation curves) or OBJ + MTL (+ an animated GLB), plus <name>_tpose files and a README. Data is left-handed;
// everything is mirrored on Z (Y-up, right-handed files). Up to 4 joints per vertex.
#include "app.h"
#include "json.h"
#include "miniz.h"
#include "stb_image_write.h"
#include <cstring>
#include <ctime>

using D4 = std::array<double, 16>;   // column-major (glTF / FBX)
static D4 I4() { return { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }; }
static D4 mirrorOf(const float* L) { static const double S[4] = { 1, 1, -1, 1 }; D4 o; for (int k = 0; k < 16; k++) o[k] = S[k & 3] * S[k >> 2] * L[k]; return o; }
static D4 mulD(const D4& A, const D4& B) { D4 C{}; for (int c = 0; c < 4; c++) for (int r = 0; r < 4; r++) { double s = 0; for (int k = 0; k < 4; k++) s += A[k * 4 + r] * B[c * 4 + k]; C[c * 4 + r] = s; } return C; }
static D4 invD(const D4& m) { M4 f; for (int k = 0; k < 16; k++) f[k] = (float)m[k]; M4 i = invert(f); D4 o; for (int k = 0; k < 16; k++) o[k] = i[k]; return o; }
struct Dec { double t[3], q[4], s[3], e[3]; };
static Dec decompose(const D4& M) {
  Dec d; double sx = std::hypot(M[0], M[1], M[2]), sy = std::hypot(M[4], M[5], M[6]), sz = std::hypot(M[8], M[9], M[10]);
  if (!sx) sx = 1; if (!sy) sy = 1; if (!sz) sz = 1;
  double det = M[0] * (M[5] * M[10] - M[6] * M[9]) - M[4] * (M[1] * M[10] - M[2] * M[9]) + M[8] * (M[1] * M[6] - M[2] * M[5]);
  if (det < 0) sx = -sx;
  const double sc[3] = { sx, sy, sz }; auto r = [&](int row, int c) { return M[c * 4 + row] / sc[c]; };
  double m00 = r(0, 0), m01 = r(0, 1), m02 = r(0, 2), m10 = r(1, 0), m11 = r(1, 1), m12 = r(1, 2), m20 = r(2, 0), m21 = r(2, 1), m22 = r(2, 2), x, y, z, w, tr = m00 + m11 + m22;
  if (tr > 0) { double s = 0.5 / std::sqrt(tr + 1); w = 0.25 / s; x = (m21 - m12) * s; y = (m02 - m20) * s; z = (m10 - m01) * s; }
  else if (m00 > m11 && m00 > m22) { double s = 2 * std::sqrt(1 + m00 - m11 - m22); w = (m21 - m12) / s; x = 0.25 * s; y = (m01 + m10) / s; z = (m02 + m20) / s; }
  else if (m11 > m22) { double s = 2 * std::sqrt(1 + m11 - m00 - m22); w = (m02 - m20) / s; x = (m01 + m10) / s; y = 0.25 * s; z = (m12 + m21) / s; }
  else { double s = 2 * std::sqrt(1 + m22 - m00 - m11); w = (m10 - m01) / s; x = (m02 + m20) / s; y = (m12 + m21) / s; z = 0.25 * s; }
  double ql = std::sqrt(x * x + y * y + z * z + w * w); if (!ql) ql = 1;
  double ey = std::asin(clampf((float)-m20, -1, 1)), ex, ez; if (std::fabs(m20) < 0.99999) { ex = std::atan2(m21, m22); ez = std::atan2(m10, m00); } else { ex = std::atan2(-m12, m11); ez = 0; }
  const double deg = 180 / 3.14159265358979;
  d.t[0] = M[12]; d.t[1] = M[13]; d.t[2] = M[14]; d.q[0] = x / ql; d.q[1] = y / ql; d.q[2] = z / ql; d.q[3] = w / ql; d.s[0] = sx; d.s[1] = sy; d.s[2] = sz; d.e[0] = ex * deg; d.e[1] = ey * deg; d.e[2] = ez * deg;
  return d;
}

// ---------------------------------------------------------------- scene
struct SJoint { int i; std::string name; int parent = -1; bool isA = false; std::vector<D4> local; D4 rest; };
struct SPart { std::string name; size_t nv, nf; std::vector<float> pos, nor, uv, w4; std::vector<u16> j4; const std::vector<u32>* index; std::vector<u8> png; std::string pngName; };
struct Scene { std::vector<SJoint> joints; std::vector<D4> root; std::vector<const Frame*> frames; std::vector<D4> bind; std::vector<SPart> parts; double fps = 55; bool animated = false; };
static void pngWrite(void* ctx, void* data, int size) { auto* v = (std::vector<u8>*)ctx; v->insert(v->end(), (u8*)data, (u8*)data + size); }
static std::string safeName(std::string s) { for (char& c : s) if (!(std::isalnum((unsigned char)c) || c == '.' || c == '-' || c == '_')) c = '_'; return s; }
static Scene buildScene(bool animated, bool rest) {
  Scene sc; const Skel& sk = A.fit.skel; const int nP = (int)sk.p.size(), nA = (int)sk.a.size();
  if (rest) sc.frames = { nullptr };
  else if (animated && A.hasAnim) for (auto& f : A.anim.frames) sc.frames.push_back(&f);
  else sc.frames = { A.hasAnim && !A.anim.frames.empty() ? &A.anim.frames[std::min<size_t>(A.frame, A.anim.frames.size() - 1)] : nullptr };
  sc.fps = A.fps; sc.animated = !rest && animated && sc.frames.size() > 1;
  for (int i = 0; i < nP + nA; i++) { SJoint j; j.i = i; j.isA = i >= nP; j.name = i < nP ? "P" + std::to_string(i) : "A" + std::to_string(i - nP); sc.joints.push_back(j); }
  std::vector<char> seen(nP + nA, 0);
  std::function<void(int, bool, int, int)> visit = [&](int b, bool isPos, int parent, int depth) {
    if (depth > 64) return; int i = isPos ? b : nP + b; if (isPos ? b >= nP : b >= nA) return; if (seen[i]) return; seen[i] = 1; sc.joints[i].parent = parent;
    for (int c : childList(isPos ? sk.p[b].child : sk.a[b].child)) visit(c, !isPos, i, depth + 1);
  };
  if (nP) visit(0, true, -1, 0);
  for (auto& j : sc.joints) {
    if (!j.isA) { M4 L = translation(sk.p[j.i].x, sk.p[j.i].y, sk.p[j.i].z); D4 m = mirrorOf(L.data()); j.rest = m; j.local.assign(sc.frames.size(), m); continue; }
    const int a = j.i - nP; j.rest = mirrorOf(&A.fit.mats[a * 16]);
    for (auto* f : sc.frames) j.local.push_back(f && (size_t)a * 16 + 16 <= f->mats.size() ? mirrorOf(&f->mats[a * 16]) : j.rest);
  }
  for (auto* f : sc.frames) { D4 L = I4(); L[13] = f ? f->posY : 0; sc.root.push_back(L); }
  sc.bind.assign(sc.joints.size(), {}); std::vector<char> done(sc.joints.size(), 0);
  std::function<D4(int)> bindOf = [&](int i) -> D4 { if (done[i]) return sc.bind[i]; auto& j = sc.joints[i]; sc.bind[i] = mulD(j.parent < 0 ? I4() : bindOf(j.parent), j.rest); done[i] = 1; return sc.bind[i]; };
  for (size_t i = 0; i < sc.joints.size(); i++) bindOf((int)i);
  // parts: bind-pose vertices (the placed model), mirrored
  for (size_t pi = 0; pi < A.placed.parts.size(); pi++) {
    const Part& p = A.placed.parts[pi]; const Weights& W = A.weights[pi]; SPart o; o.name = safeName(p.name.empty() ? "part" + std::to_string(pi) : p.name); o.nv = p.nv(); o.nf = p.nf(); o.index = &p.index;
    o.pos.resize(o.nv * 3); o.nor.resize(o.nv * 3); o.uv = p.uv; o.j4.resize(o.nv * 4); o.w4.resize(o.nv * 4);
    for (size_t v = 0; v < o.nv; v++) {
      o.pos[v * 3] = p.pos[v].x; o.pos[v * 3 + 1] = p.pos[v].y; o.pos[v * 3 + 2] = -p.pos[v].z; o.nor[v * 3] = p.nor[v].x; o.nor[v * 3 + 1] = p.nor[v].y; o.nor[v * 3 + 2] = -p.nor[v].z;
      float sum = 0; for (int k = 0; k < 4; k++) { float w = W.w[v * 4 + k]; o.j4[v * 4 + k] = w > 0 ? W.b[v * 4 + k] : 0; o.w4[v * 4 + k] = w > 0 ? w : 0; sum += o.w4[v * 4 + k]; }
      if (sum > 0) for (int k = 0; k < 4; k++) o.w4[v * 4 + k] /= sum; else { o.j4[v * 4] = W.b[v * 4]; o.w4[v * 4] = 1; }
    }
    if (p.img && p.img->w > 4) { stbi_write_png_to_func(pngWrite, &o.png, p.img->w, p.img->h, 4, p.img->rgba.data(), p.img->w * 4); o.pngName = "textures/" + o.name + ".png"; }
    sc.parts.push_back(std::move(o));
  }
  return sc;
}

// ---------------------------------------------------------------- GLB
static std::vector<u8> writeGLB(const Scene& sc, const std::string& name) {
  std::vector<u8> bin; Json gl = Json::object();
  gl.set("asset", Json::object()).set("version", "2.0"); gl.o["asset"].set("generator", "Pandu RigStudio");
  gl.set("scene", 0); Json scenes = Json::array(); Json scene0 = Json::object(); scene0.set("nodes", Json::array()); scenes.push(scene0); gl.set("scenes", scenes);
  Json nodes = Json::array(), meshes = Json::array(), views = Json::array(), accs = Json::array(), mats = Json::array(), texs = Json::array(), imgs = Json::array();
  auto view = [&](const void* data, size_t n, int target) { while (bin.size() % 4) bin.push_back(0); Json v = Json::object(); v.set("buffer", 0); v.set("byteOffset", (double)bin.size()); v.set("byteLength", (double)n); if (target) v.set("target", target); bin.insert(bin.end(), (const u8*)data, (const u8*)data + n); views.push(v); return (int)views.size() - 1; };
  auto acc = [&](const void* data, size_t n, int comp, const char* type, size_t count, int target, bool minmax = false, int nc = 0) {
    Json a = Json::object(); a.set("bufferView", view(data, n, target)); a.set("componentType", comp); a.set("count", (double)count); a.set("type", type);
    if (minmax) { const float* f = (const float*)data; Json mn = Json::array(), mx = Json::array(); for (int k = 0; k < nc; k++) { double lo = 1e300, hi = -1e300; for (size_t i = 0; i < count; i++) { lo = std::min(lo, (double)f[i * nc + k]); hi = std::max(hi, (double)f[i * nc + k]); } mn.push(lo); mx.push(hi); } a.set("min", mn); a.set("max", mx); }
    accs.push(a); return (int)accs.size() - 1;
  };
  const size_t J = sc.joints.size(); int skin = -1;
  if (J) {
    Dec r0 = decompose(sc.animated ? I4() : sc.root[0]);
    Json root = Json::object(); root.set("name", "Root"); Json t = Json::array(); for (double v : r0.t) t.push(v); root.set("translation", t); root.set("children", Json::array()); nodes.push(root);
    for (auto& j : sc.joints) { Dec d = decompose(sc.animated ? j.rest : j.local[0]); Json n = Json::object(); n.set("name", j.name); Json tt = Json::array(), q = Json::array(), s = Json::array(); for (double v : d.t) tt.push(v); for (double v : d.q) q.push(v); for (double v : d.s) s.push(v); n.set("translation", tt); n.set("rotation", q); n.set("scale", s); n.set("children", Json::array()); nodes.push(n); }
    for (size_t i = 0; i < J; i++) nodes.a[sc.joints[i].parent < 0 ? 0 : sc.joints[i].parent + 1].o["children"].push((double)(i + 1));
    for (auto& n : nodes.a) if (n.o["children"].a.empty()) n.o.erase("children");
    gl.o["scenes"].a[0].o["nodes"].push(0);
    std::vector<float> ibm(J * 16); for (size_t i = 0; i < J; i++) { D4 m = invD(sc.bind[i]); for (int k = 0; k < 16; k++) ibm[i * 16 + k] = (float)m[k]; }
    Json sk = Json::object(); Json jl = Json::array(); for (size_t i = 0; i < J; i++) jl.push((double)(i + 1)); sk.set("joints", jl); sk.set("inverseBindMatrices", acc(ibm.data(), ibm.size() * 4, 5126, "MAT4", J, 0)); sk.set("skeleton", 0);
    Json skins = Json::array(); skins.push(sk); gl.set("skins", skins); skin = 0;
  }
  for (auto& p : sc.parts) {
    Json m = Json::object(); m.set("name", p.name); Json pbr = Json::object(); pbr.set("metallicFactor", 0); pbr.set("roughnessFactor", 1);
    if (!p.png.empty()) {
      Json im = Json::object(); im.set("name", p.name); im.set("mimeType", "image/png"); im.set("bufferView", view(p.png.data(), p.png.size(), 0)); imgs.push(im);
      Json tx = Json::object(); tx.set("sampler", 0); tx.set("source", (double)(imgs.size() - 1)); texs.push(tx);
      Json bt = Json::object(); bt.set("index", (double)(texs.size() - 1)); pbr.set("baseColorTexture", bt); m.set("alphaMode", "MASK"); m.set("alphaCutoff", 0.35);
    } else { Json c = Json::array(); for (double v : { 0.75, 0.78, 0.82, 1.0 }) c.push(v); pbr.set("baseColorFactor", c); }
    m.set("pbrMetallicRoughness", pbr); m.set("doubleSided", true); mats.push(m);
    Json at = Json::object();
    at.set("POSITION", acc(p.pos.data(), p.pos.size() * 4, 5126, "VEC3", p.nv, 34962, true, 3)); at.set("NORMAL", acc(p.nor.data(), p.nor.size() * 4, 5126, "VEC3", p.nv, 34962)); at.set("TEXCOORD_0", acc(p.uv.data(), p.uv.size() * 4, 5126, "VEC2", p.nv, 34962));
    if (skin >= 0) { at.set("JOINTS_0", acc(p.j4.data(), p.j4.size() * 2, 5123, "VEC4", p.nv, 34962)); at.set("WEIGHTS_0", acc(p.w4.data(), p.w4.size() * 4, 5126, "VEC4", p.nv, 34962)); }
    Json prim = Json::object(); prim.set("attributes", at); prim.set("indices", acc(p.index->data(), p.index->size() * 4, 5125, "SCALAR", p.index->size(), 34963)); prim.set("material", (double)(mats.size() - 1));
    Json mesh = Json::object(); mesh.set("name", p.name); Json prims = Json::array(); prims.push(prim); mesh.set("primitives", prims); meshes.push(mesh);
    Json n = Json::object(); n.set("name", p.name); n.set("mesh", (double)(meshes.size() - 1)); if (skin >= 0) n.set("skin", skin); nodes.push(n);
    gl.o["scenes"].a[0].o["nodes"].push((double)(nodes.size() - 1));
  }
  if (J && sc.animated) {
    const size_t nF = sc.frames.size(); std::vector<float> times(nF); for (size_t f = 0; f < nF; f++) times[f] = (float)(f / sc.fps);
    int input = acc(times.data(), nF * 4, 5126, "SCALAR", nF, 0, true, 1);
    Json an = Json::object(); an.set("name", name.empty() ? "motion" : name); Json samplers = Json::array(), channels = Json::array();
    auto track = [&](int node, const char* path, const std::vector<float>& vals, const char* type) {
      Json s = Json::object(); s.set("input", input); s.set("output", acc(vals.data(), vals.size() * 4, 5126, type, nF, 0)); s.set("interpolation", "LINEAR"); samplers.push(s);
      Json c = Json::object(); c.set("sampler", (double)(samplers.size() - 1)); Json tg = Json::object(); tg.set("node", node); tg.set("path", path); c.set("target", tg); channels.push(c);
    };
    { std::vector<float> t(nF * 3); for (size_t f = 0; f < nF; f++) for (int k = 0; k < 3; k++) t[f * 3 + k] = (float)sc.root[f][12 + k]; track(0, "translation", t, "VEC3"); }
    for (size_t i = 0; i < J; i++) {
      auto& j = sc.joints[i]; if (!j.isA) continue;
      std::vector<float> T(nF * 3), R(nF * 4), Sc(nF * 3); double prev[4] = {}; bool hp = false;
      for (size_t f = 0; f < nF; f++) { Dec d = decompose(j.local[f]); double q[4] = { d.q[0], d.q[1], d.q[2], d.q[3] }; if (hp && prev[0] * q[0] + prev[1] * q[1] + prev[2] * q[2] + prev[3] * q[3] < 0) for (double& c : q) c = -c; std::copy(q, q + 4, prev); hp = true; for (int k = 0; k < 3; k++) { T[f * 3 + k] = (float)d.t[k]; Sc[f * 3 + k] = (float)d.s[k]; } for (int k = 0; k < 4; k++) R[f * 4 + k] = (float)q[k]; }
      track((int)i + 1, "translation", T, "VEC3"); track((int)i + 1, "rotation", R, "VEC4"); track((int)i + 1, "scale", Sc, "VEC3");
    }
    an.set("samplers", samplers); an.set("channels", channels); Json anims = Json::array(); anims.push(an); gl.set("animations", anims);
  }
  gl.set("nodes", nodes); gl.set("meshes", meshes); gl.set("bufferViews", views); gl.set("accessors", accs); gl.set("materials", mats);
  if (!texs.a.empty()) { gl.set("textures", texs); gl.set("images", imgs); Json smp = Json::object(); smp.set("magFilter", 9729); smp.set("minFilter", 9987); smp.set("wrapS", 10497); smp.set("wrapT", 10497); Json sa = Json::array(); sa.push(smp); gl.set("samplers", sa); }
  while (bin.size() % 4) bin.push_back(0);
  Json buf = Json::object(); buf.set("byteLength", (double)bin.size()); Json bufs = Json::array(); bufs.push(buf); gl.set("buffers", bufs);
  std::string js = toJson(gl); while (js.size() % 4) js += ' ';
  std::vector<u8> out(12 + 8 + js.size() + 8 + bin.size());
  auto w32 = [&](size_t o, u32 v) { std::memcpy(&out[o], &v, 4); };
  w32(0, 0x46546c67); w32(4, 2); w32(8, (u32)out.size()); w32(12, (u32)js.size()); w32(16, 0x4e4f534a); std::memcpy(&out[20], js.data(), js.size());
  size_t b0 = 20 + js.size(); w32(b0, (u32)bin.size()); w32(b0 + 4, 0x004e4942); std::memcpy(&out[b0 + 8], bin.data(), bin.size());
  return out;
}

// ---------------------------------------------------------------- FBX 7.4 binary
struct FP { char t; double d = 0; long long l = 0; int i = 0; std::string s; std::vector<double> ad; std::vector<int> ai; std::vector<long long> al; std::vector<float> af; };
struct FN { std::string name; std::vector<FP> props; std::vector<FN> kids; };
static FP pI(int v) { FP p; p.t = 'I'; p.i = v; return p; } static FP pL(long long v) { FP p; p.t = 'L'; p.l = v; return p; } static FP pD(double v) { FP p; p.t = 'D'; p.d = v; return p; }
static FP pS(std::string v) { FP p; p.t = 'S'; p.s = std::move(v); return p; } static FP pC(bool v) { FP p; p.t = 'C'; p.i = v; return p; } static FP pR(std::string v) { FP p; p.t = 'R'; p.s = std::move(v); return p; }
static FP pd(std::vector<double> v) { FP p; p.t = 'd'; p.ad = std::move(v); return p; } static FP pi(std::vector<int> v) { FP p; p.t = 'i'; p.ai = std::move(v); return p; }
static FP pl(std::vector<long long> v) { FP p; p.t = 'l'; p.al = std::move(v); return p; } static FP pf(std::vector<float> v) { FP p; p.t = 'f'; p.af = std::move(v); return p; }
static FN N(std::string name, std::vector<FP> props = {}, std::vector<FN> kids = {}) { return { std::move(name), std::move(props), std::move(kids) }; }
static std::string nm(const std::string& name, const char* cls) { return name + std::string("\x00\x01", 2) + cls; }
static FN p70(std::vector<std::vector<FP>> ps) { FN n = N("Properties70"); for (auto& p : ps) n.kids.push_back(N("P", p)); return n; }
static std::vector<FP> pv3(const char* name, double x, double y, double z) { return { pS(name), pS(name), pS(""), pS("A"), pD(x), pD(y), pD(z) }; }
static void encodeNode(const FN& n, std::vector<u8>& o) {
  auto put32 = [&](u32 v) { u8 b[4]; std::memcpy(b, &v, 4); o.insert(o.end(), b, b + 4); };
  size_t head = o.size(); o.resize(o.size() + 13); o.insert(o.end(), n.name.begin(), n.name.end());
  size_t pstart = o.size();
  for (auto& p : n.props) {
    o.push_back((u8)p.t);
    auto raw = [&](const void* d, size_t sz) { o.insert(o.end(), (const u8*)d, (const u8*)d + sz); };
    switch (p.t) {
      case 'C': o.push_back((u8)p.i); break; case 'I': raw(&p.i, 4); break; case 'L': raw(&p.l, 8); break; case 'D': raw(&p.d, 8); break;
      case 'S': case 'R': put32((u32)p.s.size()); raw(p.s.data(), p.s.size()); break;
      default: {
        size_t cnt = p.t == 'd' ? p.ad.size() : p.t == 'i' ? p.ai.size() : p.t == 'l' ? p.al.size() : p.af.size(), sz = p.t == 'd' || p.t == 'l' ? 8 : 4;
        put32((u32)cnt); put32(0); put32((u32)(cnt * sz));
        if (p.t == 'd') raw(p.ad.data(), cnt * 8); else if (p.t == 'i') raw(p.ai.data(), cnt * 4); else if (p.t == 'l') raw(p.al.data(), cnt * 8); else raw(p.af.data(), cnt * 4);
      }
    }
  }
  u32 plen = (u32)(o.size() - pstart);
  if (!n.kids.empty()) { for (auto& k : n.kids) encodeNode(k, o); o.resize(o.size() + 13, 0); }
  u32 endOff = (u32)o.size(), np = (u32)n.props.size(); u8 nl = (u8)n.name.size();
  std::memcpy(&o[head], &endOff, 4); std::memcpy(&o[head + 4], &np, 4); std::memcpy(&o[head + 8], &plen, 4); o[head + 12] = nl;
}
static std::vector<u8> encodeFBX(const std::vector<FN>& top) {
  std::vector<u8> o; const char* magic = "Kaydara FBX Binary  "; o.insert(o.end(), magic, magic + 20); o.push_back(0); o.push_back(0x1a); o.push_back(0); u32 ver = 7400; o.insert(o.end(), (u8*)&ver, (u8*)&ver + 4);
  for (auto& n : top) encodeNode(n, o);
  o.resize(o.size() + 13, 0);
  const u8 f1[16] = { 0xfa, 0xbc, 0xab, 0x09, 0xd0, 0xc8, 0xd4, 0x66, 0xb1, 0x76, 0xfb, 0x83, 0x1c, 0xf7, 0x26, 0x7e }; o.insert(o.end(), f1, f1 + 16); o.resize(o.size() + 4, 0);
  size_t pad = (16 - o.size() % 16) % 16; o.resize(o.size() + (pad ? pad : 16), 0);
  o.insert(o.end(), (u8*)&ver, (u8*)&ver + 4); o.resize(o.size() + 120, 0);
  const u8 f2[16] = { 0xf8, 0x5a, 0x8c, 0x6a, 0xde, 0xf5, 0xd9, 0x7e, 0xec, 0xe9, 0x0c, 0xe3, 0x75, 0x8f, 0x29, 0x0b }; o.insert(o.end(), f2, f2 + 16);
  return o;
}
static std::vector<double> vecD(const D4& m) { return std::vector<double>(m.begin(), m.end()); }
static std::vector<u8> writeFBX(const Scene& sc, const std::string& name) {
  long long id = 1000000; auto nid = [&]() { return ++id; };
  std::vector<FN> objects, conns; std::map<std::string, int> counts;
  auto C = [&](long long a, long long b, const char* prop = nullptr) { if (prop) conns.push_back(N("C", { pS("OP"), pL(a), pL(b), pS(prop) })); else conns.push_back(N("C", { pS("OO"), pL(a), pL(b) })); };
  std::vector<long long> jIds; long long rootId = sc.joints.empty() ? 0 : nid();
  if (rootId) {
    Dec r0 = decompose(sc.animated ? I4() : sc.root[0]);
    objects.push_back(N("Model", { pL(rootId), pS(nm("Root", "Model")), pS("Null") }, { N("Version", { pI(232) }), p70({ pv3("Lcl Translation", r0.t[0], r0.t[1], r0.t[2]) }), N("Shading", { pC(true) }), N("Culling", { pS("CullingOff") }) })); counts["Model"]++;
    C(rootId, 0);
    for (auto& j : sc.joints) {
      long long mid = nid(), aid = nid(); jIds.push_back(mid); Dec d = decompose(sc.animated ? j.rest : j.local[0]);
      objects.push_back(N("NodeAttribute", { pL(aid), pS(nm(j.name, "NodeAttribute")), pS("LimbNode") }, { p70({ { pS("Size"), pS("double"), pS("Number"), pS(""), pD(1) } }), N("TypeFlags", { pS("Skeleton") }) })); counts["NodeAttribute"]++;
      objects.push_back(N("Model", { pL(mid), pS(nm(j.name, "Model")), pS("LimbNode") }, { N("Version", { pI(232) }), p70({ pv3("Lcl Translation", d.t[0], d.t[1], d.t[2]), pv3("Lcl Rotation", d.e[0], d.e[1], d.e[2]), pv3("Lcl Scaling", d.s[0], d.s[1], d.s[2]) }), N("Shading", { pC(true) }), N("Culling", { pS("CullingOff") }) })); counts["Model"]++;
      C(aid, mid);
    }
    for (size_t i = 0; i < sc.joints.size(); i++) C(jIds[i], sc.joints[i].parent < 0 ? rootId : jIds[sc.joints[i].parent]);
  }
  std::vector<std::pair<long long, D4>> poseNodes; for (size_t i = 0; i < sc.joints.size(); i++) poseNodes.push_back({ jIds[i], sc.bind[i] });
  for (auto& p : sc.parts) {
    long long gid = nid(), mid = nid(), matId = nid();
    std::vector<double> verts(p.pos.begin(), p.pos.end()), nrm; std::vector<int> pvi, uvIdx; const auto& I = *p.index; pvi.reserve(I.size()); uvIdx.reserve(I.size()); nrm.reserve(I.size() * 3);
    for (size_t f = 0; f < p.nf; f++) { int a = I[f * 3], b = I[f * 3 + 1], c = I[f * 3 + 2]; pvi.push_back(a); pvi.push_back(b); pvi.push_back(~c); uvIdx.push_back(a); uvIdx.push_back(b); uvIdx.push_back(c); for (int v : { a, b, c }) for (int k = 0; k < 3; k++) nrm.push_back(p.nor[v * 3 + k]); }
    std::vector<double> uvs; uvs.reserve(p.nv * 2); for (size_t v = 0; v < p.nv; v++) { uvs.push_back(p.uv[v * 2]); uvs.push_back(1 - p.uv[v * 2 + 1]); }
    objects.push_back(N("Geometry", { pL(gid), pS(nm(p.name, "Geometry")), pS("Mesh") }, {
      p70({}), N("GeometryVersion", { pI(124) }), N("Vertices", { pd(std::move(verts)) }), N("PolygonVertexIndex", { pi(std::move(pvi)) }),
      N("LayerElementNormal", { pI(0) }, { N("Version", { pI(101) }), N("Name", { pS("") }), N("MappingInformationType", { pS("ByPolygonVertex") }), N("ReferenceInformationType", { pS("Direct") }), N("Normals", { pd(std::move(nrm)) }) }),
      N("LayerElementUV", { pI(0) }, { N("Version", { pI(101) }), N("Name", { pS("UVMap") }), N("MappingInformationType", { pS("ByPolygonVertex") }), N("ReferenceInformationType", { pS("IndexToDirect") }), N("UV", { pd(std::move(uvs)) }), N("UVIndex", { pi(std::move(uvIdx)) }) }),
      N("LayerElementMaterial", { pI(0) }, { N("Version", { pI(101) }), N("Name", { pS("") }), N("MappingInformationType", { pS("AllSame") }), N("ReferenceInformationType", { pS("IndexToDirect") }), N("Materials", { pi({ 0 }) }) }),
      N("Layer", { pI(0) }, { N("Version", { pI(100) }), N("LayerElement", {}, { N("Type", { pS("LayerElementNormal") }), N("TypedIndex", { pI(0) }) }), N("LayerElement", {}, { N("Type", { pS("LayerElementMaterial") }), N("TypedIndex", { pI(0) }) }), N("LayerElement", {}, { N("Type", { pS("LayerElementUV") }), N("TypedIndex", { pI(0) }) }) }),
    })); counts["Geometry"]++;
    objects.push_back(N("Model", { pL(mid), pS(nm(p.name, "Model")), pS("Mesh") }, { N("Version", { pI(232) }), p70({}), N("Shading", { pC(true) }), N("Culling", { pS("CullingOff") }) })); counts["Model"]++;
    objects.push_back(N("Material", { pL(matId), pS(nm(p.name, "Material")), pS("") }, { N("Version", { pI(102) }), N("ShadingModel", { pS("Phong") }), N("MultiLayer", { pI(0) }), p70({ { pS("DiffuseColor"), pS("Color"), pS(""), pS("A"), pD(1), pD(1), pD(1) }, { pS("DiffuseFactor"), pS("Number"), pS(""), pS("A"), pD(1) } }) })); counts["Material"]++;
    C(mid, 0); C(gid, mid); C(matId, mid);
    if (!p.png.empty()) {
      long long tid = nid(), vid = nid(); const std::string& file = p.pngName;
      objects.push_back(N("Video", { pL(vid), pS(nm(p.name, "Video")), pS("Clip") }, { N("Type", { pS("Clip") }), p70({ { pS("Path"), pS("KString"), pS("XRefUrl"), pS(""), pS(file) } }), N("UseMipMap", { pI(0) }), N("Filename", { pS(file) }), N("RelativeFilename", { pS(file) }) })); counts["Video"]++;
      objects.push_back(N("Texture", { pL(tid), pS(nm(p.name, "Texture")), pS("") }, { N("Type", { pS("TextureVideoClip") }), N("Version", { pI(202) }), N("TextureName", { pS(nm(p.name, "Texture")) }),
        p70({ { pS("UVSet"), pS("KString"), pS(""), pS(""), pS("UVMap") }, { pS("UseMaterial"), pS("bool"), pS(""), pS(""), pI(1) } }),
        N("Media", { pS(nm(p.name, "Video")) }), N("FileName", { pS(file) }), N("RelativeFilename", { pS(file) }), N("ModelUVTranslation", { pD(0), pD(0) }), N("ModelUVScaling", { pD(1), pD(1) }), N("Texture_Alpha_Source", { pS("None") }), N("Cropping", { pI(0), pI(0), pI(0), pI(0) }) })); counts["Texture"]++;
      C(vid, tid); C(tid, matId, "DiffuseColor");
    }
    if (!sc.joints.empty()) {
      long long skinId = nid();
      objects.push_back(N("Deformer", { pL(skinId), pS(nm(p.name, "Deformer")), pS("Skin") }, { N("Version", { pI(101) }), N("Link_DeformAcuracy", { pD(50) }) })); counts["Deformer"]++;
      C(skinId, gid);
      std::map<int, std::pair<std::vector<int>, std::vector<double>>> byJoint;
      for (size_t v = 0; v < p.nv; v++) for (int k = 0; k < 4; k++) { float w = p.w4[v * 4 + k]; if (w <= 0) continue; auto& e = byJoint[p.j4[v * 4 + k]]; e.first.push_back((int)v); e.second.push_back(w); }
      for (auto& [j, e] : byJoint) {
        long long cid = nid(); const D4& link = sc.bind[j];
        objects.push_back(N("Deformer", { pL(cid), pS(nm(p.name + "_" + sc.joints[j].name, "SubDeformer")), pS("Cluster") }, { N("Version", { pI(100) }), N("UserData", { pS(""), pS("") }),
          N("Indexes", { pi(e.first) }), N("Weights", { pd(e.second) }), N("Transform", { pd(vecD(invD(link))) }), N("TransformLink", { pd(vecD(link)) }) })); counts["Deformer"]++;
        C(cid, skinId); C(jIds[j], cid);
      }
      poseNodes.push_back({ mid, I4() });
    }
  }
  if (!sc.joints.empty()) {
    long long poseId = nid(); FN pose = N("Pose", { pL(poseId), pS(nm("BIND_POSES", "Pose")), pS("BindPose") }, { N("Type", { pS("BindPose") }), N("Version", { pI(100) }), N("NbPoseNodes", { pI((int)poseNodes.size()) }) });
    for (auto& [n, M] : poseNodes) pose.kids.push_back(N("PoseNode", {}, { N("Node", { pL(n) }), N("Matrix", { pd(vecD(M)) }) }));
    objects.push_back(pose); counts["Pose"]++;
  }
  const long long KT = 46186158000LL; const size_t nF = sc.frames.size(); const long long stop = std::llround(std::max<size_t>(1, nF - 1) / sc.fps * KT);
  if (!sc.joints.empty() && sc.animated) {
    long long stackId = nid(), layerId = nid(); std::vector<long long> times(nF); for (size_t f = 0; f < nF; f++) times[f] = std::llround(f / sc.fps * KT);
    objects.push_back(N("AnimationStack", { pL(stackId), pS(nm(name.empty() ? "motion" : name, "AnimStack")), pS("") }, { p70({ { pS("LocalStop"), pS("KTime"), pS("Time"), pS(""), pL(stop) }, { pS("ReferenceStop"), pS("KTime"), pS("Time"), pS(""), pL(stop) } }) })); counts["AnimationStack"]++;
    objects.push_back(N("AnimationLayer", { pL(layerId), pS(nm("BaseLayer", "AnimLayer")), pS("") })); counts["AnimationLayer"]++;
    C(layerId, stackId);
    auto curveNode = [&](long long model, const char* prop, const char* sh, const std::array<std::vector<float>, 3>& series) {
      long long cn = nid();
      objects.push_back(N("AnimationCurveNode", { pL(cn), pS(nm(sh, "AnimCurveNode")), pS("") }, { p70({ { pS("d|X"), pS("Number"), pS(""), pS("A"), pD(series[0][0]) }, { pS("d|Y"), pS("Number"), pS(""), pS("A"), pD(series[1][0]) }, { pS("d|Z"), pS("Number"), pS(""), pS("A"), pD(series[2][0]) } }) })); counts["AnimationCurveNode"]++;
      C(cn, layerId); C(cn, model, prop);
      const char* ax[3] = { "d|X", "d|Y", "d|Z" };
      for (int k = 0; k < 3; k++) {
        long long cv = nid();
        objects.push_back(N("AnimationCurve", { pL(cv), pS(nm("", "AnimCurve")), pS("") }, { N("Default", { pD(series[k][0]) }), N("KeyVer", { pI(4009) }), N("KeyTime", { pl(times) }), N("KeyValueFloat", { pf(series[k]) }), N("KeyAttrFlags", { pi({ 24840 }) }), N("KeyAttrDataFloat", { pf({ 0, 0, 9.419963346924634e-30f, 0 }) }), N("KeyAttrRefCount", { pi({ (int)nF }) }) })); counts["AnimationCurve"]++;
        C(cv, cn, ax[k]);
      }
    };
    { std::array<std::vector<float>, 3> s; for (int k = 0; k < 3; k++) for (auto& M : sc.root) s[k].push_back((float)M[12 + k]); curveNode(rootId, "Lcl Translation", "T", s); }
    for (size_t i = 0; i < sc.joints.size(); i++) {
      auto& j = sc.joints[i]; if (!j.isA) continue;
      std::vector<Dec> ds; for (auto& M : j.local) ds.push_back(decompose(M));
      std::array<std::vector<float>, 3> T, R, Sx;
      for (int k = 0; k < 3; k++) for (auto& d : ds) { T[k].push_back((float)d.t[k]); R[k].push_back((float)d.e[k]); Sx[k].push_back((float)d.s[k]); }
      for (auto& a : R) for (size_t k = 1; k < a.size(); k++) { while (a[k] - a[k - 1] > 180) a[k] -= 360; while (a[k] - a[k - 1] < -180) a[k] += 360; }
      curveNode(jIds[i], "Lcl Translation", "T", T); curveNode(jIds[i], "Lcl Rotation", "R", R); curveNode(jIds[i], "Lcl Scaling", "S", Sx);
    }
  }
  int total = 1; for (auto& [k, n] : counts) total += n;
  FN defs = N("Definitions", {}, { N("Version", { pI(100) }), N("Count", { pI(total) }), N("ObjectType", { pS("GlobalSettings") }, { N("Count", { pI(1) }) }) });
  for (auto& [k, n] : counts) defs.kids.push_back(N("ObjectType", { pS(k) }, { N("Count", { pI(n) }) }));
  auto ip = [](const char* n, int v) { return std::vector<FP>{ pS(n), pS("int"), pS("Integer"), pS(""), pI(v) }; };
  std::vector<FN> top = {
    N("FBXHeaderExtension", {}, { N("FBXHeaderVersion", { pI(1003) }), N("FBXVersion", { pI(7400) }), N("EncryptionType", { pI(0) }),
      N("CreationTimeStamp", {}, { N("Version", { pI(1000) }), N("Year", { pI(1970) }), N("Month", { pI(1) }), N("Day", { pI(1) }), N("Hour", { pI(10) }), N("Minute", { pI(0) }), N("Second", { pI(0) }), N("Millisecond", { pI(0) }) }),
      N("Creator", { pS("Pandu RigStudio") }) }),
    N("FileId", { pR(std::string("\x28\xb3\x2a\xeb\xb6\x24\xcc\xc2\xbf\xc8\xb0\x2a\xa9\x2b\xfc\xf1", 16)) }),
    N("CreationTime", { pS("1970-01-01 10:00:00:000") }), N("Creator", { pS("Pandu RigStudio") }),
    N("GlobalSettings", {}, { N("Version", { pI(1000) }), p70({ ip("UpAxis", 1), ip("UpAxisSign", 1), ip("FrontAxis", 2), ip("FrontAxisSign", 1), ip("CoordAxis", 0), ip("CoordAxisSign", 1), ip("OriginalUpAxis", 1), ip("OriginalUpAxisSign", 1),
      { pS("UnitScaleFactor"), pS("double"), pS("Number"), pS(""), pD(100) }, { pS("OriginalUnitScaleFactor"), pS("double"), pS("Number"), pS(""), pD(100) },
      { pS("TimeMode"), pS("enum"), pS(""), pS(""), pI(14) }, { pS("CustomFrameRate"), pS("double"), pS("Number"), pS(""), pD(sc.fps) },
      { pS("TimeSpanStart"), pS("KTime"), pS("Time"), pS(""), pL(0) }, { pS("TimeSpanStop"), pS("KTime"), pS("Time"), pS(""), pL(stop) } }) }),
    N("Documents", {}, { N("Count", { pI(1) }), N("Document", { pL(nid()), pS(""), pS("Scene") }, { p70({}), N("RootNode", { pL(0) }) }) }),
    N("References"), defs, N("Objects", {}, std::move(objects)), N("Connections", {}, std::move(conns)),
  };
  return encodeFBX(top);
}

// ---------------------------------------------------------------- OBJ (current pose / rest pose)
static std::string sceneOBJ(const Scene& sc, const std::string& name, bool posed) {
  std::string out = "# Pandu RigStudio - " + name + (posed ? " current pose" : " rest pose") + "\nmtllib " + name + (posed ? "" : "_tpose") + ".mtl\n"; size_t base = 1;
  std::vector<M4> sk = posed ? skinOf(currentPalette()) : std::vector<M4>();
  for (size_t pi = 0; pi < sc.parts.size(); pi++) {
    auto& p = sc.parts[pi]; out += "o " + p.name + "\nusemtl " + p.name + "\n";
    const Part& src = A.placed.parts[pi]; const Weights& W = A.weights[pi];
    for (size_t i = 0; i < p.nv; i++) {
      V3 q = src.pos[i];
      if (posed) { V3 r{}; for (int k = 0; k < 4; k++) { float w = W.w[i * 4 + k]; if (w > 0) r = r + xform(sk[W.b[i * 4 + k]], q) * w; } q = r; }
      out += strf("v %.6f %.6f %.6f\n", q.x, q.y, -q.z);
    }
    for (size_t i = 0; i < p.nv; i++) out += strf("vt %.6f %.6f\n", p.uv[i * 2], 1 - p.uv[i * 2 + 1]);
    for (size_t i = 0; i < p.nv; i++) out += strf("vn %.5f %.5f %.5f\n", p.nor[i * 3], p.nor[i * 3 + 1], p.nor[i * 3 + 2]);
    auto& I = *p.index; for (size_t f = 0; f < p.nf; f++) { size_t a = I[f * 3] + base, b = I[f * 3 + 1] + base, c = I[f * 3 + 2] + base; out += strf("f %zu/%zu/%zu %zu/%zu/%zu %zu/%zu/%zu\n", a, a, a, b, b, b, c, c, c); }
    base += p.nv;
  }
  return out;
}
static std::string sceneMTL(const Scene& sc) { std::string o; for (auto& p : sc.parts) o += "newmtl " + p.name + "\nKd 1 1 1\n" + (p.png.empty() ? "" : "map_Kd " + p.pngName + "\n") + "\n"; return o; }

// ---------------------------------------------------------------- ZIP + entry point
bool exportZip(const std::string& path, const std::string& format, bool animation, std::string& summary, const std::string& motionName) {
  if (!A.rigged) { summary = T("Nothing to export"); return false; }
  std::string safe = safeName(A.imported.name.empty() ? "model" : A.imported.name);
  const bool animated = animation && A.hasAnim && A.anim.frames.size() > 1;
  std::string motion = safeName(!motionName.empty() ? motionName : A.motion ? A.motion->label : "motion");
  Scene sc = buildScene(animated, false), rest = buildScene(false, true);
  std::vector<std::pair<std::string, std::vector<u8>>> files;
  auto addText = [&](const std::string& n, const std::string& s) { files.push_back({ n, std::vector<u8>(s.begin(), s.end()) }); };
  auto pngs = [&]() { for (auto& p : sc.parts) if (!p.png.empty()) files.push_back({ p.pngName, p.png }); };
  if (format == "obj") { addText(safe + ".obj", sceneOBJ(sc, safe, true)); addText(safe + ".mtl", sceneMTL(sc)); pngs(); if (animated) files.push_back({ safe + "_anim.glb", writeGLB(sc, motion) }); }
  else if (format == "fbx") { files.push_back({ safe + ".fbx", writeFBX(sc, motion) }); pngs(); }
  else files.push_back({ safe + ".glb", writeGLB(sc, motion) });
  if (format == "fbx") files.push_back({ safe + "_tpose.fbx", writeFBX(rest, "tpose") });
  else files.push_back({ safe + (format == "obj" ? "_tpose_rigged.glb" : "_tpose.glb"), writeGLB(rest, "tpose") });
  if (format == "obj") { addText(safe + "_tpose.obj", sceneOBJ(rest, safe, false)); addText(safe + "_tpose.mtl", sceneMTL(rest)); }
  std::time_t now = std::time(nullptr); char ts[32]; std::strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%SZ", std::gmtime(&now));
  std::string up = format; for (char& c : up) c = (char)std::toupper((unsigned char)c);
  std::string readme = std::string("Exported by Pandu RigStudio - ") + ts + "\r\n" + "Format: " + up + (animated ? strf(", animation \"%s\" (%zu frames at %g fps)", motion.c_str(), sc.frames.size(), sc.fps) : std::string(", current pose")) + "\r\nParts: ";
  for (size_t i = 0; i < sc.parts.size(); i++) readme += (i ? ", " : "") + sc.parts[i].name;
  readme += "\r\n" + strf("Skeleton: %zu joints (P = position bones, A = angle bones) + Root (vertical offset)", sc.joints.size()) + "\r\n" + safe + "_tpose.* : the rigged base pose (every angle bone at rest). Animated files use the same pose as their rest/bind pose.\r\n"
    "Animation: one key per frame for every angle bone plus the Root translation.\r\n" + (format == "obj" ? std::string("OBJ holds the current pose only (OBJ cannot store animation); ") + (animated ? safe + "_anim.glb" : "no motion was playing") + " carries the animated, skinned model.\r\n" : "") +
    "Units: 1 unit = 1 m in the FBX/GLB headers. Y is up; left-handed data mirrored on Z.\r\nSkinning: up to 4 joints per vertex (smooth weights).\r\n";
  addText("README.txt", readme);
  mz_zip_archive z{}; if (!mz_zip_writer_init_heap(&z, 0, 0)) { summary = "zip"; return false; }
  size_t total = 0;
  for (auto& [n, d] : files) { mz_zip_writer_add_mem(&z, n.c_str(), d.data(), d.size(), MZ_DEFAULT_LEVEL); total += d.size(); }
  void* buf = nullptr; size_t sz = 0; mz_zip_writer_finalize_heap_archive(&z, &buf, &sz);
  bool ok = writeFile(path, buf, sz); mz_zip_writer_end(&z);
  summary = T("Exported {n} files ({mb} MB)", { {"n", std::to_string(files.size())}, {"mb", strf("%.2f", sz / 1048576.0)} });
  return ok;
}
