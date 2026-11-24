// Pandu RigStudio: shared math and small helpers.
// Conventions:
//   4x4 matrices are row-major with row vectors (v' = v * M), translation in m[12..14]; data is left-handed and the
//   3D view mirrors Z.
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
#include <algorithm>
#include <functional>

using u8 = uint8_t; using u16 = uint16_t; using u32 = uint32_t; using i16 = int16_t;

struct V3 { float x = 0, y = 0, z = 0; };
inline V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline V3 operator*(V3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
inline V3 operator/(V3 a, float s) { return { a.x / s, a.y / s, a.z / s }; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
inline float len(V3 a) { return std::sqrt(dot(a, a)); }
inline V3 norm(V3 a) { float l = len(a); return l > 0 ? a / l : V3{ 0, 0, 0 }; }
inline float& at(V3& v, int k) { return k == 0 ? v.x : k == 1 ? v.y : v.z; }
inline float get(const V3& v, int k) { return k == 0 ? v.x : k == 1 ? v.y : v.z; }

using M4 = std::array<float, 16>;
inline M4 ident() { return { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }; }
inline M4 translation(float x, float y, float z) { M4 m = ident(); m[12] = x; m[13] = y; m[14] = z; return m; }
// C = A * B (row vectors: first A, then B)
inline M4 mul(const M4& A, const M4& B) {
  M4 C{};
  for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) C[r * 4 + c] = A[r * 4] * B[c] + A[r * 4 + 1] * B[4 + c] + A[r * 4 + 2] * B[8 + c] + A[r * 4 + 3] * B[12 + c];
  return C;
}
inline V3 xform(const M4& M, V3 v) { return { v.x * M[0] + v.y * M[4] + v.z * M[8] + M[12], v.x * M[1] + v.y * M[5] + v.z * M[9] + M[13], v.x * M[2] + v.y * M[6] + v.z * M[10] + M[14] }; }
inline V3 xdir(const M4& M, V3 v) { return { v.x * M[0] + v.y * M[4] + v.z * M[8], v.x * M[1] + v.y * M[5] + v.z * M[9], v.x * M[2] + v.y * M[6] + v.z * M[10] }; }
inline V3 transOf(const M4& M) { return { M[12], M[13], M[14] }; }
M4 invert(const M4& m);
// rigid inverse (rotation part orthonormal): R^T, -t R^T
inline M4 invertRigid(const M4& M) {
  M4 I = ident();
  for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) I[r * 4 + c] = M[c * 4 + r];
  V3 t = { M[12], M[13], M[14] };
  I[12] = -(t.x * I[0] + t.y * I[4] + t.z * I[8]); I[13] = -(t.x * I[1] + t.y * I[5] + t.z * I[9]); I[14] = -(t.x * I[2] + t.y * I[6] + t.z * I[10]);
  return I;
}

// 3x3 helpers (row-vector rotations, as autorig.js vm3 / mm3 / tr3)
using M3 = std::array<float, 9>;
inline M3 I3() { return { 1, 0, 0, 0, 1, 0, 0, 0, 1 }; }
inline V3 vm3(V3 v, const M3& R) { return { v.x * R[0] + v.y * R[3] + v.z * R[6], v.x * R[1] + v.y * R[4] + v.z * R[7], v.x * R[2] + v.y * R[5] + v.z * R[8] }; }
inline M3 mm3(const M3& A, const M3& B) { M3 C{}; for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) C[r * 3 + c] = A[r * 3] * B[c] + A[r * 3 + 1] * B[3 + c] + A[r * 3 + 2] * B[6 + c]; return C; }
inline M3 tr3(const M3& R) { return { R[0], R[3], R[6], R[1], R[4], R[7], R[2], R[5], R[8] }; }

inline float smoothstep01(float t) { return t <= 0 ? 0 : t >= 1 ? 1 : t * t * (3 - 2 * t); }
inline float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }

// text helpers
std::string lower(std::string s);
std::string fmtNum(double v);   // thousands separators of the current language
std::string strf(const char* fmt, ...);
std::vector<u8> readFile(const std::string& path);
bool writeFile(const std::string& path, const void* data, size_t n);
bool appendFile(const std::string& path, const std::string& text);   // logs of the test automation
std::string appDataDir();   // settings, session, autosaves (platform.h: platDataDir)
