// OpenGL 3.3 renderer: skinned meshes (4 bones per vertex on the GPU), overlays (lines, points), grid, camera.
// Vertex positions are in data space (left-handed); the shader mirrors Z for the view.
#pragma once
#include "core.h"
#include "model.h"
#include "gl.h"

extern unsigned g_skinVer;
struct GpuMesh {
  GLuint vao = 0, vbo[6] = {}, ibo = 0, tex = 0; size_t nv = 0, ni = 0; bool hasSkin = false, hasColor = false;
  mutable GLuint vaoSk[2] = {}, skBuf[2][2] = {}; mutable uint64_t skKey[2] = {};   // skKey: what the posed buffers hold (Renderer::skinPass)   // per view slot: skinned positions / normals (transform feedback) and the VAO that draws them
  void ensureSk(int slot) const;
  void upload(const Part& p);
  void uploadSkin(const std::vector<u16>& bones, const std::vector<float>& weights);   // 4 per vertex (both raise g_skinVer)
  void updateSkin(const std::vector<u16>& bones, const std::vector<float>& weights, size_t first, size_t count);
  void uploadColors(const std::vector<float>& rgb);                                    // heat map / bone colours (3 per vertex)
  void updateColors(const std::vector<float>& rgb, size_t first, size_t count);
  void dropColors() { hasColor = false; }
  void updatePositions(const std::vector<V3>& pos);
  void release();
};
struct Camera {
  V3 target{ 0, 0.2f, 0 };   // view space (Z already mirrored)
  float yaw = 0.35f, pitch = 0.18f, dist = 2.4f, fov = 40.f, zoom = 1.f; bool ortho = false;
  int w = 1, h = 1;
  V3 eye() const;
  std::array<float, 16> view() const, proj() const, viewProj() const;   // column-major for GL
  void orbit(float dx, float dy) { yaw -= dx * 0.008f; pitch = clampf(pitch + dy * 0.008f, -1.55f, 1.55f); }
  void pan(float dx, float dy);
  void dolly(float f);
  void frame(V3 center, float size);
  void lookAxis(int axis, bool negative);   // 0 x, 1 y, 2 z (view space)
  bool project(V3 p, float& sx, float& sy) const;   // view-space point -> pixel in the viewport (false: behind)
  void ray(float sx, float sy, V3& o, V3& d) const; // pixel -> ray in view space
  int alignedAxis() const;                          // -1 or 0..5 (+x,-x,+y,-y,+z,-z)
};
struct LineVert { float x, y, z; u32 rgba; };

class Renderer {
public:
  bool init(std::string& err);
  void beginFrame(int x, int y, int w, int h, const Camera& cam, float r = 0.04f, float g = 0.05f, float b = 0.07f, const int* clip = nullptr);   // clip: x y w h (GL), kept until endClip()
  void endClip();
  // skin: per palette slot the matrix bind -> pose (row-vector layout); nullptr = no skinning (raw positions)
  void drawMesh(const GpuMesh& m, const std::vector<M4>* skin, bool heat, float alpha = 1);
  void drawLines(const std::vector<LineVert>& v, bool onTop, float width = 1.5f);
  void drawPoints(const std::vector<LineVert>& v, bool onTop, float size = 8);
  void drawGrid(float size, int lines);
  float brightness = 1.35f, pxScale = 1;
  int slot = 0;   // 0 the main view, 1 the pose-check view (separate skinned buffers)   // pxScale: line widths and point sizes (screen density)
private:
  void skinPass(const GpuMesh& m, const std::vector<M4>& skin);
  GLuint meshProg = 0, lineProg = 0, skinProg = 0, palUbo = 0, lineVao = 0, lineVbo = 0; const void* lastSkin = nullptr; const void* lastSkinH = nullptr; uint64_t skinHash = 0;
  GLint uVP = -1, uSkin = -1, uHeat = -1, uLift = -1, uLight = -1, uTex = -1, uAlpha = -1, lVP = -1, lPoint = -1, lRound = -1;
  std::array<float, 16> vp{};
};
std::array<float, 16> mulCM(const std::array<float, 16>& a, const std::array<float, 16>& b);   // column-major a * b
