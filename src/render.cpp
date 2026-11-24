// renderer
#include "render.h"
#include <cstring>
// performance experiments (Android: adb shell setprop debug.rigstudio.exp N; read every 2 s by plat_android.cpp)
//   1 = no skinning, 2 = the model is not drawn
int g_rsExp = 0;

// shaders: GLSL 3.30 (desktop) or GLSL ES 3.00 (Android); the version line is added by compile()
static const char* MESH_VS = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNor; layout(location=2) in vec2 aUV;
layout(location=3) in uvec4 aBone; layout(location=4) in vec4 aW; layout(location=5) in vec3 aCol;
uniform mat4 uVP; uniform int uSkin;
// the skinning palette as a uniform block: the rows of the row-vector matrices are read as columns, so uB[k] = M^T
// and uB[k] * v = v * M. (A uniform block is far faster than texture fetches on mobile GPUs.)
layout(std140) uniform Pal { mat4 uB[256]; };
out vec3 vN; out vec2 vUV; out vec3 vCol;
mat4 bone(uint b) { return uB[int(b)]; }
void main() {
  vec4 p = vec4(aPos, 1.0); vec3 n = aNor;
  if (uSkin != 0) {
    // the texture rows are the rows of the row-vector matrices: mat4(rows) as columns = M^T, so M^T * v = v * M
    mat4 m = aW.x * bone(aBone.x) + aW.y * bone(aBone.y) + aW.z * bone(aBone.z) + aW.w * bone(aBone.w);
    if (aW.x + aW.y + aW.z + aW.w < 0.001) m = bone(aBone.x);
    p = m * p; n = mat3(m) * n;
  }
  p.z = -p.z; n.z = -n.z;   // left-handed data -> view
  vN = normalize(n); vUV = aUV; vCol = aCol;
  gl_Position = uVP * p;
})";
// the skinning pass (transform feedback): the 4-bone blend runs once per vertex and per frame and writes posed
// positions and normals (data space) into buffers; the draw then uses them like a static mesh. Tile-based mobile
// GPUs run the vertex shader of a draw again for every screen tile, so skinning inside the draw was paid many times
// per frame (measured on an Adreno 618 with 537k vertices: 220 ms per frame with MSAA 4x, skinning inside the draw).
static const char* SKIN_VS = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNor;
layout(location=3) in uvec4 aBone; layout(location=4) in vec4 aW;
layout(std140) uniform Pal { mat4 uB[256]; };
out vec3 oPos; out vec3 oNor;
mat4 bone(uint b) { return uB[int(b)]; }
void main() {
  mat4 m = aW.x * bone(aBone.x) + aW.y * bone(aBone.y) + aW.z * bone(aBone.z) + aW.w * bone(aBone.w);
  if (aW.x + aW.y + aW.z + aW.w < 0.001) m = bone(aBone.x);
  oPos = (m * vec4(aPos, 1.0)).xyz; oNor = mat3(m) * aNor;
  gl_Position = vec4(0.0);
})";
static const char* SKIN_FS = R"(
out vec4 o; void main() { o = vec4(0.0); })";
static const char* MESH_FS = R"(
in vec3 vN; in vec2 vUV; in vec3 vCol; out vec4 o;
uniform sampler2D uTex; uniform int uHeat; uniform float uLift; uniform float uLight; uniform float uAlpha;
void main() {
  vec4 base = uHeat != 0 ? vec4(vCol, 1.0) : texture(uTex, vUV);
  if (uHeat == 0 && base.a < 0.35) discard;
  vec3 c = pow(base.rgb, vec3(2.2));   // to linear
  vec3 n = normalize(gl_FrontFacing ? vN : -vN);
  float hemi = mix(0.5, 1.0, n.y * 0.5 + 0.5);
  vec3 sky = vec3(1.0), ground = vec3(0.533, 0.6, 0.667);
  vec3 light = mix(ground, sky, n.y * 0.5 + 0.5) * 1.6 * uLight * 0.33;
  light += max(dot(n, normalize(vec3(2.0, 4.0, 3.0))), 0.0) * 1.4 * uLight * vec3(1.0);
  light += max(dot(n, normalize(vec3(-3.0, 1.5, -2.0))), 0.0) * 0.6 * uLight * vec3(1.0);
  vec3 col = c * light * hemi;
  col = pow(clamp(col, 0.0, 1.0), vec3(1.0 / 2.2));   // to sRGB
  if (uHeat == 0) col = pow(clamp(col, 0.0, 1.0), vec3(1.0 / uLift));
  o = vec4(col, uAlpha);
})";
static const char* LINE_VS = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec4 aCol;
uniform mat4 uVP; uniform float uPoint; out vec4 vCol;
void main() { vCol = aCol; gl_Position = uVP * vec4(aPos, 1.0); gl_PointSize = uPoint; })";
static const char* LINE_FS = R"(
in vec4 vCol; out vec4 o; uniform int uRound;
void main() {
  if (uRound != 0) { vec2 d = gl_PointCoord * 2.0 - 1.0; float r = dot(d, d); if (r > 1.0) discard; if (r > 0.55) { o = vec4(0.0, 0.0, 0.0, vCol.a); return; } }
  o = vCol; })";

static GLuint compile(const char* vs, const char* fs, std::string& err, const char* const* tfVars = nullptr, int nTf = 0) {
  #ifdef RS_GLES
  static const char* HEAD = "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n";
#else
  static const char* HEAD = "#version 330 core\n";
#endif
  auto sh = [&](GLenum t, const char* s) { GLuint id = glCreateShader(t); const char* src[2] = { HEAD, s }; glShaderSource(id, 2, src, nullptr); glCompileShader(id); GLint ok; glGetShaderiv(id, GL_COMPILE_STATUS, &ok); if (!ok) { char log[2048]; glGetShaderInfoLog(id, sizeof log, nullptr, log); err += log; } return id; };
  GLuint v = sh(GL_VERTEX_SHADER, vs), f = sh(GL_FRAGMENT_SHADER, fs), p = glCreateProgram();
  glAttachShader(p, v); glAttachShader(p, f); if (nTf) glTransformFeedbackVaryings(p, nTf, tfVars, GL_SEPARATE_ATTRIBS);
  glLinkProgram(p); GLint ok; glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) { char log[2048]; glGetProgramInfoLog(p, sizeof log, nullptr, log); err += log; }
  glDeleteShader(v); glDeleteShader(f); return p;
}
bool Renderer::init(std::string& err) {
  meshProg = compile(MESH_VS, MESH_FS, err); lineProg = compile(LINE_VS, LINE_FS, err);
  { static const char* const vars[2] = { "oPos", "oNor" }; skinProg = compile(SKIN_VS, SKIN_FS, err, vars, 2); }
  if (!err.empty()) return false;
  uVP = glGetUniformLocation(meshProg, "uVP"); uSkin = glGetUniformLocation(meshProg, "uSkin"); uHeat = glGetUniformLocation(meshProg, "uHeat");
  uLift = glGetUniformLocation(meshProg, "uLift"); uLight = glGetUniformLocation(meshProg, "uLight"); uTex = glGetUniformLocation(meshProg, "uTex"); uAlpha = glGetUniformLocation(meshProg, "uAlpha");
  lVP = glGetUniformLocation(lineProg, "uVP"); lPoint = glGetUniformLocation(lineProg, "uPoint"); lRound = glGetUniformLocation(lineProg, "uRound");
  glUniformBlockBinding(meshProg, glGetUniformBlockIndex(meshProg, "Pal"), 0); glUniformBlockBinding(skinProg, glGetUniformBlockIndex(skinProg, "Pal"), 0);
  glGenBuffers(1, &palUbo); glBindBuffer(GL_UNIFORM_BUFFER, palUbo); glBufferData(GL_UNIFORM_BUFFER, 256 * 64, nullptr, GL_DYNAMIC_DRAW); glBindBuffer(GL_UNIFORM_BUFFER, 0);
  glGenVertexArrays(1, &lineVao); glGenBuffers(1, &lineVbo);
  glBindVertexArray(lineVao); glBindBuffer(GL_ARRAY_BUFFER, lineVbo);
  glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(LineVert), (void*)0);
  glEnableVertexAttribArray(1); glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(LineVert), (void*)12);
  glBindVertexArray(0);
  return true;
}
void Renderer::beginFrame(int x, int y, int w, int h, const Camera& cam, float r, float g, float b, const int* clip) {
  glViewport(x, y, w, h); glEnable(GL_SCISSOR_TEST);
  if (clip) { int x0 = std::max(x, clip[0]), y0 = std::max(y, clip[1]), x1 = std::min(x + w, clip[0] + clip[2]), y1 = std::min(y + h, clip[1] + clip[3]); glScissor(x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)); }
  else glScissor(x, y, w, h);
  glClearColor(r, g, b, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); if (!clip) glDisable(GL_SCISSOR_TEST);
  glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL); glDisable(GL_CULL_FACE);
#ifndef RS_GLES
  glEnable(GL_PROGRAM_POINT_SIZE);
#endif
  vp = cam.viewProj(); lastSkin = nullptr; lastSkinH = nullptr;
}
void Renderer::endClip() { glDisable(GL_SCISSOR_TEST); }
void Renderer::skinPass(const GpuMesh& m, const std::vector<M4>& skin) {
  m.ensureSk(slot);
  // the posed buffers are kept between frames: a still pose (T-pose, weight paint, a paused motion) is skinned only once.
  // The key: the palette contents + g_skinVer (any weight or position upload)
  if (&skin != lastSkinH) { uint64_t h = 1469598103934665603ull; auto b = (const unsigned char*)skin.data(); for (size_t i = 0, n = skin.size() * sizeof(M4); i < n; i++) { h ^= b[i]; h *= 1099511628211ull; } skinHash = h; lastSkinH = &skin; }
  const uint64_t key = (skinHash ^ ((uint64_t)g_skinVer * 0x9E3779B97F4A7C15ull)) | 1;
  if (m.skKey[slot] == key && !(g_rsExp & 8)) return;
  m.skKey[slot] = key;
  glUseProgram(skinProg);
  glBindBufferBase(GL_UNIFORM_BUFFER, 0, palUbo);
  if (&skin != lastSkin) {   // one upload per palette; a fresh buffer each time so the GPU never waits for the previous frame
    glBindBuffer(GL_UNIFORM_BUFFER, palUbo); glBufferData(GL_UNIFORM_BUFFER, 256 * 64, nullptr, GL_DYNAMIC_DRAW);
    glBufferSubData(GL_UNIFORM_BUFFER, 0, (GLsizeiptr)(std::min<size_t>(256, skin.size()) * 64), skin.data()); glBindBuffer(GL_UNIFORM_BUFFER, 0); lastSkin = &skin;
  }
  glEnable(GL_RASTERIZER_DISCARD);
  glBindVertexArray(m.vao);
  glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, m.skBuf[slot][0]); glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 1, m.skBuf[slot][1]);
  glBeginTransformFeedback(GL_POINTS); glDrawArrays(GL_POINTS, 0, (GLsizei)m.nv); glEndTransformFeedback();
  glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0); glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 1, 0);
  glBindVertexArray(0); glDisable(GL_RASTERIZER_DISCARD);
}
void Renderer::drawMesh(const GpuMesh& m, const std::vector<M4>* skin, bool heat, float alpha) {
  if (!m.vao) return;
  if (g_rsExp & 2) return;
  // skinned meshes: the bone blend runs once in skinPass (transform feedback); the draw reads the posed buffers
  // (experiment 4: skin inside the draw shader instead, the old path, for comparisons)
  const bool doSkin = skin && m.hasSkin && !skin->empty() && !(g_rsExp & 1), pre = doSkin && m.vaoSk[0] && !(g_rsExp & 4);
  if (pre) skinPass(m, *skin);
  glUseProgram(meshProg); glUniformMatrix4fv(uVP, 1, GL_FALSE, vp.data());
  glUniform1i(uSkin, doSkin && !pre); glUniform1i(uHeat, heat && m.hasColor); glUniform1f(uLift, std::max(1.f, brightness)); glUniform1f(uLight, std::min(brightness, 1.6f)); glUniform1f(uAlpha, alpha);
  glBindBufferBase(GL_UNIFORM_BUFFER, 0, palUbo);
  if (doSkin && !pre && skin != lastSkin) {   // one upload per palette; a fresh buffer each time so the GPU never waits for the previous frame
    glBindBuffer(GL_UNIFORM_BUFFER, palUbo); glBufferData(GL_UNIFORM_BUFFER, 256 * 64, nullptr, GL_DYNAMIC_DRAW);
    glBufferSubData(GL_UNIFORM_BUFFER, 0, (GLsizeiptr)(std::min<size_t>(256, skin->size()) * 64), skin->data()); glBindBuffer(GL_UNIFORM_BUFFER, 0); lastSkin = skin;
  }
  glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, m.tex); glUniform1i(uTex, 0);
  if (alpha < 1) { glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); }
  glBindVertexArray(pre ? m.vaoSk[slot] : m.vao);
  if (!m.hasColor) glVertexAttrib4f(5, 1, 1, 1, 1);
  glDrawElements(GL_TRIANGLES, (GLsizei)m.ni, GL_UNSIGNED_INT, nullptr);
  glBindVertexArray(0); glDisable(GL_BLEND);
}
void Renderer::drawLines(const std::vector<LineVert>& v, bool onTop, float width) {
  if (v.empty()) return;
  glUseProgram(lineProg); glUniformMatrix4fv(lVP, 1, GL_FALSE, vp.data()); glUniform1f(lPoint, 1); glUniform1i(lRound, 0);
  if (onTop) glDisable(GL_DEPTH_TEST);
  glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); glLineWidth(width * pxScale);
  glBindVertexArray(lineVao); glBindBuffer(GL_ARRAY_BUFFER, lineVbo); glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(LineVert), v.data(), GL_STREAM_DRAW);
  glDrawArrays(GL_LINES, 0, (GLsizei)v.size());
  glBindVertexArray(0); glDisable(GL_BLEND); glEnable(GL_DEPTH_TEST);
}
void Renderer::drawPoints(const std::vector<LineVert>& v, bool onTop, float size) {
  if (v.empty()) return;
  glUseProgram(lineProg); glUniformMatrix4fv(lVP, 1, GL_FALSE, vp.data()); glUniform1f(lPoint, size * pxScale); glUniform1i(lRound, 1);
  if (onTop) glDisable(GL_DEPTH_TEST);
  glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glBindVertexArray(lineVao); glBindBuffer(GL_ARRAY_BUFFER, lineVbo); glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(LineVert), v.data(), GL_STREAM_DRAW);
  glDrawArrays(GL_POINTS, 0, (GLsizei)v.size());
  glBindVertexArray(0); glDisable(GL_BLEND); glEnable(GL_DEPTH_TEST);
}
void Renderer::drawGrid(float size, int n) {
  std::vector<LineVert> v; const float h = size / 2;
  for (int i = 0; i <= n; i++) {
    float t = -h + size * i / n; u32 c = i == n / 2 ? 0xff997755u : 0xff40342au;   // ABGR
    v.push_back({ t, 0, -h, c }); v.push_back({ t, 0, h, c }); v.push_back({ -h, 0, t, c }); v.push_back({ h, 0, t, c });
  }
  drawLines(v, false, 1);
}

// ---------------------------------------------------------------- meshes
void GpuMesh::upload(const Part& p) {
  release(); nv = p.nv(); ni = p.index.size();
  glGenVertexArrays(1, &vao); glBindVertexArray(vao); glGenBuffers(6, vbo); glGenBuffers(1, &ibo);
  glBindBuffer(GL_ARRAY_BUFFER, vbo[0]); glBufferData(GL_ARRAY_BUFFER, nv * 12, p.pos.data(), GL_STATIC_DRAW); glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
  glBindBuffer(GL_ARRAY_BUFFER, vbo[1]); glBufferData(GL_ARRAY_BUFFER, nv * 12, p.nor.data(), GL_STATIC_DRAW); glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
  glBindBuffer(GL_ARRAY_BUFFER, vbo[2]); glBufferData(GL_ARRAY_BUFFER, nv * 8, p.uv.data(), GL_STATIC_DRAW); glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo); glBufferData(GL_ELEMENT_ARRAY_BUFFER, ni * 4, p.index.data(), GL_STATIC_DRAW);
  glBindVertexArray(0);
  glGenTextures(1, &tex); glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, p.img->w, p.img->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, p.img->rgba.data());
  glGenerateMipmap(GL_TEXTURE_2D);
}
unsigned g_skinVer = 0;   // raised on every weight upload: views that keep a picture (the pose-check map) redraw
void GpuMesh::uploadSkin(const std::vector<u16>& bones, const std::vector<float>& w) {
  g_skinVer++; glBindVertexArray(vao);
  glBindBuffer(GL_ARRAY_BUFFER, vbo[3]); glBufferData(GL_ARRAY_BUFFER, bones.size() * 2, bones.data(), GL_DYNAMIC_DRAW); glEnableVertexAttribArray(3); glVertexAttribIPointer(3, 4, GL_UNSIGNED_SHORT, 0, nullptr);
  glBindBuffer(GL_ARRAY_BUFFER, vbo[4]); glBufferData(GL_ARRAY_BUFFER, w.size() * 4, w.data(), GL_DYNAMIC_DRAW); glEnableVertexAttribArray(4); glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, 0, nullptr);
  glBindVertexArray(0); hasSkin = true;
  ensureSk(0);
}
// skinned positions / normals per view slot (0 the main view, 1 the pose-check view). Each view needs its own buffers:
// tile-based GPUs run a frame's draws late, so a second skinning pass into the same buffers overwrote the first pose
// before the main view was drawn (seen on an Adreno 618: the T-pose model showed only scattered pieces)
void GpuMesh::ensureSk(int slot) const {
  if (vaoSk[slot]) return;
  glGenBuffers(2, skBuf[slot]);
  for (int k = 0; k < 2; k++) { glBindBuffer(GL_ARRAY_BUFFER, skBuf[slot][k]); glBufferData(GL_ARRAY_BUFFER, nv * 12, nullptr, GL_DYNAMIC_COPY); }
  glGenVertexArrays(1, &vaoSk[slot]); glBindVertexArray(vaoSk[slot]);
  glBindBuffer(GL_ARRAY_BUFFER, skBuf[slot][0]); glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
  glBindBuffer(GL_ARRAY_BUFFER, skBuf[slot][1]); glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
  glBindBuffer(GL_ARRAY_BUFFER, vbo[2]); glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
  if (hasColor) { glBindBuffer(GL_ARRAY_BUFFER, vbo[5]); glEnableVertexAttribArray(5); glVertexAttribPointer(5, 3, GL_FLOAT, GL_FALSE, 0, nullptr); }
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
  glBindVertexArray(0); glBindBuffer(GL_ARRAY_BUFFER, 0);
}
void GpuMesh::updateSkin(const std::vector<u16>& bones, const std::vector<float>& w, size_t first, size_t count) {
  if (!hasSkin || !count) return;
  g_skinVer++; glBindBuffer(GL_ARRAY_BUFFER, vbo[3]); glBufferSubData(GL_ARRAY_BUFFER, first * 8, count * 8, bones.data() + first * 4);
  glBindBuffer(GL_ARRAY_BUFFER, vbo[4]); glBufferSubData(GL_ARRAY_BUFFER, first * 16, count * 16, w.data() + first * 4);
}
void GpuMesh::uploadColors(const std::vector<float>& rgb) {
  glBindVertexArray(vao);
  glBindBuffer(GL_ARRAY_BUFFER, vbo[5]); glBufferData(GL_ARRAY_BUFFER, rgb.size() * 4, rgb.data(), GL_DYNAMIC_DRAW); glEnableVertexAttribArray(5); glVertexAttribPointer(5, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
  for (GLuint v : vaoSk) if (v) { glBindVertexArray(v); glEnableVertexAttribArray(5); glVertexAttribPointer(5, 3, GL_FLOAT, GL_FALSE, 0, nullptr); }
  glBindVertexArray(0); hasColor = true;
}
void GpuMesh::updateColors(const std::vector<float>& rgb, size_t first, size_t count) {
  if (!hasColor || !count) return;
  glBindBuffer(GL_ARRAY_BUFFER, vbo[5]); glBufferSubData(GL_ARRAY_BUFFER, first * 12, count * 12, rgb.data() + first * 3);
}
void GpuMesh::updatePositions(const std::vector<V3>& pos) { if (!vao) return; g_skinVer++; glBindBuffer(GL_ARRAY_BUFFER, vbo[0]); glBufferSubData(GL_ARRAY_BUFFER, 0, pos.size() * 12, pos.data()); }
void GpuMesh::release() {
  if (vao) glDeleteVertexArrays(1, &vao); if (vbo[0]) glDeleteBuffers(6, vbo); if (ibo) glDeleteBuffers(1, &ibo); if (tex) glDeleteTextures(1, &tex);
  for (int s = 0; s < 2; s++) { if (vaoSk[s]) glDeleteVertexArrays(1, &vaoSk[s]); if (skBuf[s][0]) glDeleteBuffers(2, skBuf[s]); vaoSk[s] = 0; skBuf[s][0] = skBuf[s][1] = 0; }
  vao = ibo = tex = 0; std::memset(vbo, 0, sizeof vbo); nv = ni = 0; hasSkin = hasColor = false;
}

// ---------------------------------------------------------------- camera (view space = data with Z mirrored)
std::array<float, 16> mulCM(const std::array<float, 16>& a, const std::array<float, 16>& b) {
  std::array<float, 16> c{}; for (int col = 0; col < 4; col++) for (int r = 0; r < 4; r++) { float s = 0; for (int k = 0; k < 4; k++) s += a[k * 4 + r] * b[col * 4 + k]; c[col * 4 + r] = s; } return c;
}
V3 Camera::eye() const { float cp = std::cos(pitch); return target + V3{ std::sin(yaw) * cp, std::sin(pitch), std::cos(yaw) * cp } * dist; }
std::array<float, 16> Camera::view() const {
  V3 e = eye(), f = norm(target - e), up{ 0, 1, 0 }; V3 s = norm(cross(f, up)); if (len(s) < 1e-6f) s = { 1, 0, 0 }; V3 u = cross(s, f);
  return { s.x, u.x, -f.x, 0, s.y, u.y, -f.y, 0, s.z, u.z, -f.z, 0, -dot(s, e), -dot(u, e), dot(f, e), 1 };
}
std::array<float, 16> Camera::proj() const {
  const float a = (float)w / std::max(1, h), nr = std::max(1e-4f, dist / 500), fr = dist * 100;
  if (ortho) { float hh = dist * std::tan(fov * 3.14159265f / 360) / zoom, hw = hh * a, n = -dist * 50, f = dist * 50; return { 1 / hw, 0, 0, 0, 0, 1 / hh, 0, 0, 0, 0, -2 / (f - n), 0, 0, 0, -(f + n) / (f - n), 1 }; }
  float t = 1 / std::tan(fov * 3.14159265f / 360);
  return { t / a, 0, 0, 0, 0, t, 0, 0, 0, 0, (fr + nr) / (nr - fr), -1, 0, 0, 2 * fr * nr / (nr - fr), 0 };
}
std::array<float, 16> Camera::viewProj() const { return mulCM(proj(), view()); }
void Camera::pan(float dx, float dy) {
  V3 e = eye(), f = norm(target - e), s = norm(cross(f, { 0, 1, 0 })), u = cross(s, f);
  float k = (ortho ? 2 * dist * std::tan(fov * 3.14159265f / 360) / zoom : 2 * dist * std::tan(fov * 3.14159265f / 360)) / std::max(1, h);
  target = target - s * (dx * k) + u * (dy * k);
}
void Camera::dolly(float f) { if (ortho) zoom = clampf(zoom / f, 0.02f, 200); else dist = clampf(dist * f, 1e-3f, 1e5f); }
void Camera::frame(V3 c, float size) { target = c; dist = std::max(1e-3f, size * 1.4f); zoom = 1; }
void Camera::lookAxis(int axis, bool negative) {
  const float s = negative ? -1.f : 1.f;
  if (axis == 0) { yaw = s * 1.5707963f; pitch = 0; } else if (axis == 2) { yaw = negative ? 3.14159265f : 0; pitch = 0; } else { pitch = s * 1.5697963f; }
}
bool Camera::project(V3 p, float& sx, float& sy) const {
  auto m = viewProj(); float x = m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12], y = m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13], ww = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
  if (ww <= 1e-6f) return false;
  sx = (x / ww + 1) * 0.5f * w; sy = (1 - y / ww) * 0.5f * h; return true;
}
void Camera::ray(float sx, float sy, V3& o, V3& d) const {
  V3 e = eye(), f = norm(target - e), s = norm(cross(f, { 0, 1, 0 })), u = cross(s, f);
  float nx = sx / w * 2 - 1, ny = 1 - sy / h * 2, th = std::tan(fov * 3.14159265f / 360), a = (float)w / std::max(1, h);
  if (ortho) { float hh = dist * th / zoom; o = e + s * (nx * hh * a) + u * (ny * hh) - f * (dist * 50); d = f; }
  else { o = e; d = norm(f + s * (nx * th * a) + u * (ny * th)); }
}
int Camera::alignedAxis() const {
  V3 d = norm(eye() - target);
  const V3 ax[6] = { {1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1} };
  for (int i = 0; i < 6; i++) if (dot(d, ax[i]) > 0.9995f) return i;
  return -1;
}
