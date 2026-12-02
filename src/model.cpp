// model import: files / zip, FBX (ufbx), glTF/GLB (cgltf), OBJ+MTL, textures (stb_image, DDS)
#include "model.h"
#include "i18n.h"
#include "miniz.h"
#include "ufbx.h"
#define CGLTF_IMPLEMENTATION
#include "cgltf.h"
#include "stb_image.h"
#include <cstring>
#include <unordered_map>
#include <sstream>

static std::string baseName(std::string p) { for (char& c : p) if (c == '\\') c = '/'; size_t k = p.find_last_of('/'); return k == std::string::npos ? p : p.substr(k + 1); }
static bool endsWith(const std::string& s, const char* e) { size_t n = std::strlen(e); return s.size() >= n && lower(s.substr(s.size() - n)) == e; }
static const char* MODEL_EXTS[] = { ".fbx", ".glb", ".gltf", ".obj" };
static int modelRank(const std::string& n) { for (int i = 0; i < 4; i++) if (endsWith(n, MODEL_EXTS[i])) return i; return -1; }

// ---------------------------------------------------------------- files
bool collectFiles(const std::vector<std::string>& paths, FileSet& out, std::string& err) {
  out = {}; out.sources = paths;
  auto add = [&](std::string path, std::vector<u8>&& data) {
    for (char& c : path) if (c == '\\') c = '/';
    if (path.find("__MACOSX/") != std::string::npos || path.empty() || path.back() == '/' || data.empty()) return;
    std::string name = baseName(path), key = lower(name);
    if (!out.files.count(key)) out.files[key] = { name, path, std::move(data) };
  };
  for (auto& p : paths) {
    std::vector<u8> buf = readFile(p);
    if (buf.empty()) { err = T("{name}: not a readable ZIP ({err})", { {"name", baseName(p)}, {"err", "read"} }); continue; }
    if (endsWith(p, ".zip")) {
      mz_zip_archive z{};
      if (!mz_zip_reader_init_mem(&z, buf.data(), buf.size(), 0)) { err = T("{name}: not a readable ZIP ({err})", { {"name", baseName(p)}, {"err", "zip"} }); return false; }
      for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z); i++) {
        mz_zip_archive_file_stat st; if (!mz_zip_reader_file_stat(&z, i, &st) || st.m_is_directory) continue;
        size_t n = 0; void* d = mz_zip_reader_extract_to_heap(&z, i, &n, 0); if (!d) continue;
        std::vector<u8> v((u8*)d, (u8*)d + n); mz_free(d); add(st.m_filename, std::move(v));
      }
      mz_zip_reader_end(&z);
    } else add(p, std::move(buf));
  }
  for (auto& [k, f] : out.files) if (modelRank(f.name) >= 0) out.models.push_back(&f);
  std::sort(out.models.begin(), out.models.end(), [](const FileEntry* a, const FileEntry* b) { int ra = modelRank(a->name), rb = modelRank(b->name); return ra != rb ? ra < rb : a->data.size() > b->data.size(); });
  return true;
}

// ---------------------------------------------------------------- images
std::shared_ptr<Image> solidImage(float r, float g, float b) {
  auto img = std::make_shared<Image>(); img->w = img->h = 4; img->rgba.resize(64);
  for (int i = 0; i < 16; i++) { img->rgba[i * 4] = (u8)std::lround(clampf(r, 0, 1) * 255); img->rgba[i * 4 + 1] = (u8)std::lround(clampf(g, 0, 1) * 255); img->rgba[i * 4 + 2] = (u8)std::lround(clampf(b, 0, 1) * 255); img->rgba[i * 4 + 3] = 255; }
  return img;
}
static void c565(u16 v, int* o) { o[0] = ((v >> 11) & 31) * 255 / 31; o[1] = ((v >> 5) & 63) * 255 / 63; o[2] = (v & 31) * 255 / 31; }
static void colorBlock(const u8* s, u8* px, bool dxt1) {
  u16 a = s[0] | s[1] << 8, b = s[2] | s[3] << 8; int c[4][4]; c565(a, c[0]); c565(b, c[1]); c[0][3] = c[1][3] = 255;
  if (!dxt1 || a > b) { for (int k = 0; k < 3; k++) { c[2][k] = (2 * c[0][k] + c[1][k]) / 3; c[3][k] = (c[0][k] + 2 * c[1][k]) / 3; } c[2][3] = c[3][3] = 255; }
  else { for (int k = 0; k < 3; k++) { c[2][k] = (c[0][k] + c[1][k]) >> 1; c[3][k] = 0; } c[2][3] = 255; c[3][3] = 0; }
  u32 bits = s[4] | s[5] << 8 | s[6] << 16 | (u32)s[7] << 24;
  for (int i = 0; i < 16; i++) { int k = (bits >> (2 * i)) & 3; for (int q = 0; q < 4; q++) px[i * 4 + q] = (u8)c[k][q]; }
}
static std::shared_ptr<Image> decodeDDS(const std::vector<u8>& u) {
  if (u.size() < 128) return nullptr;
  auto rd = [&](size_t o) { u32 v; std::memcpy(&v, u.data() + o, 4); return v; };
  u32 h = rd(12), w = rd(16), pf = rd(80), four = rd(84), bits = rd(88), masks[4] = { rd(92), rd(96), rd(100), rd(104) };
  if (!w || !h || w > 16384 || h > 16384) return nullptr;
  auto img = std::make_shared<Image>(); img->w = w; img->h = h; img->rgba.assign((size_t)w * h * 4, 255);
  const u8* src = u.data() + 128; size_t srcN = u.size() - 128;
  if (pf & 0x4) {
    char f[5] = { (char)(four & 255), (char)(four >> 8 & 255), (char)(four >> 16 & 255), (char)(four >> 24), 0 };
    int bs = !std::strcmp(f, "DXT1") ? 8 : 16; bool d1 = bs == 8, d3 = !std::strcmp(f, "DXT2") || !std::strcmp(f, "DXT3"), d5 = !std::strcmp(f, "DXT4") || !std::strcmp(f, "DXT5");
    if (!d1 && !d3 && !d5) return nullptr;
    u32 bw = std::max(1u, (w + 3) >> 2), bh = std::max(1u, (h + 3) >> 2); u8 px[64];
    for (u32 by = 0; by < bh; by++) for (u32 bx = 0; bx < bw; bx++) {
      size_t o = (size_t)(by * bw + bx) * bs; if (o + bs > srcN) break;
      const u8* s = src + o;
      if (d1) colorBlock(s, px, true);
      else {
        colorBlock(s + 8, px, false);
        if (d3) for (int i = 0; i < 16; i++) px[i * 4 + 3] = ((s[i >> 1] >> ((i & 1) * 4)) & 15) * 17;
        else {
          int a0 = s[0], a1 = s[1], a[8] = { a0, a1 };
          if (a0 > a1) for (int i = 1; i < 7; i++) a[i + 1] = ((7 - i) * a0 + i * a1) / 7; else { for (int i = 1; i < 5; i++) a[i + 1] = ((5 - i) * a0 + i * a1) / 5; a[6] = 0; a[7] = 255; }
          u32 lo = s[2] | s[3] << 8 | s[4] << 16, hi = s[5] | s[6] << 8 | s[7] << 16;
          for (int i = 0; i < 16; i++) { int k = i < 8 ? (lo >> (3 * i)) & 7 : (hi >> (3 * (i - 8))) & 7; px[i * 4 + 3] = (u8)a[k]; }
        }
      }
      for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) { u32 x = bx * 4 + i, y = by * 4 + j; if (x >= w || y >= h) continue; std::memcpy(&img->rgba[((size_t)y * w + x) * 4], px + (j * 4 + i) * 4, 4); }
    }
    return img;
  }
  int bpp = bits >> 3; if (bpp < 1 || bpp > 4 || (size_t)w * h * bpp > srcN) return nullptr;
  u32 am = (pf & 3) ? masks[3] : 0;
  auto ch = [](u32 m, int& s, int& mx) { if (!m) { mx = 0; return; } s = 0; while (!((m >> s) & 1)) s++; int n = 0; while (s + n < 32 && ((m >> (s + n)) & 1)) n++; mx = (1 << n) - 1; };
  int rs, rM, gs, gM, bs2, bM, as, aM; ch(masks[0], rs, rM); ch(masks[1], gs, gM); ch(masks[2], bs2, bM); ch(am, as, aM);
  bool lum = pf & 0x20000;
  for (u32 y = 0; y < h; y++) for (u32 x = 0; x < w; x++) {
    size_t o = ((size_t)y * w + x) * bpp; u32 v = 0; for (int k = 0; k < bpp; k++) v |= (u32)src[o + k] << (8 * k);
    auto get = [&](u32 m, int s, int mx) { return mx ? (u8)std::lround(((v & m) >> s) * 255.0 / mx) : (u8)0; };
    u8* p = &img->rgba[((size_t)y * w + x) * 4];
    if (lum) p[0] = p[1] = p[2] = get(masks[0], rs, rM); else { p[0] = get(masks[0], rs, rM); p[1] = get(masks[1], gs, gM); p[2] = get(masks[2], bs2, bM); }
    p[3] = aM ? get(am, as, aM) : 255;
  }
  return img;
}
std::shared_ptr<Image> decodeImage(const std::vector<u8>& data, const std::string& name) {
  if (data.size() >= 4 && !std::memcmp(data.data(), "DDS ", 4)) return decodeDDS(data);
  int w, h, n; stbi_uc* p = stbi_load_from_memory(data.data(), (int)data.size(), &w, &h, &n, 4);
  if (!p) return nullptr;
  auto img = std::make_shared<Image>(); img->w = w; img->h = h; img->rgba.assign(p, p + (size_t)w * h * 4); stbi_image_free(p);
  (void)name; return img;
}

// ---------------------------------------------------------------- triangle buckets -> parts
namespace {
struct Bucket { std::string name; std::shared_ptr<Image> img; float color[3] = { 0.8f, 0.8f, 0.8f }; bool hasTex = false, hasN = true; std::vector<float> P, N, U; };
struct Key { long long v[8]; bool operator==(const Key& o) const { return !std::memcmp(v, o.v, sizeof v); } };
struct KeyHash { size_t operator()(const Key& k) const { size_t h = 1469598103934665603ull; for (long long x : k.v) { h ^= (size_t)x; h *= 1099511628211ull; } return h; } };
}
static std::string clean(std::string s) { for (char& c : s) if (!(std::isalnum((unsigned char)c) || c == '.' || c == '-' || c == '_')) c = '_'; return s.empty() ? "part" : s; }

static void finish(std::map<std::string, Bucket>& buckets, Imported& out) {
  for (auto& [key, b] : buckets) {
    size_t n = b.P.size() / 3; if (n < 3) continue;
    Part p; p.name = clean(b.name);
    std::unordered_map<Key, u32, KeyHash> map; map.reserve(n);
    for (size_t i = 0; i < n; i++) {
      Key k; const float* v[8] = { &b.P[i * 3], &b.P[i * 3 + 1], &b.P[i * 3 + 2], &b.N[i * 3], &b.N[i * 3 + 1], &b.N[i * 3 + 2], &b.U[i * 2], &b.U[i * 2 + 1] };
      for (int q = 0; q < 8; q++) k.v[q] = std::llround(*v[q] * 1e6);
      if (!b.hasN) k.v[3] = k.v[4] = k.v[5] = 0;
      auto it = map.find(k);
      if (it == map.end()) {
        u32 id = (u32)p.pos.size(); map.emplace(k, id);
        // right-handed, Y up -> left-handed: mirror Z
        p.pos.push_back({ b.P[i * 3], b.P[i * 3 + 1], -b.P[i * 3 + 2] }); p.nor.push_back({ b.N[i * 3], b.N[i * 3 + 1], -b.N[i * 3 + 2] });
        p.uv.push_back(b.U[i * 2]); p.uv.push_back(b.U[i * 2 + 1]); p.index.push_back(id);
      } else p.index.push_back(it->second);
    }
    if (!b.hasN) {   // smooth normals from the faces (area weighted)
      for (auto& v : p.nor) v = { 0, 0, 0 };
      for (size_t t = 0; t + 2 < p.index.size(); t += 3) { V3 a = p.pos[p.index[t]], bb = p.pos[p.index[t + 1]], c = p.pos[p.index[t + 2]]; V3 fn = cross(bb - a, c - a); for (int k = 0; k < 3; k++) p.nor[p.index[t + k]] = p.nor[p.index[t + k]] + fn; }
      for (auto& v : p.nor) { v = norm(v); if (len(v) == 0) v = { 0, 1, 0 }; }
    }
    if (b.hasTex && b.img) { p.img = b.img; out.stats.textures++; } else p.img = solidImage(b.color[0], b.color[1], b.color[2]);
    out.stats.nv += p.nv(); out.stats.nf += p.nf();
    out.parts.push_back(std::move(p));
  }
}
static std::shared_ptr<Image> findImage(const FileSet& set, std::map<std::string, std::shared_ptr<Image>>& cache, const std::string& path, Imported& out) {
  if (path.empty()) return nullptr;
  std::string key = lower(baseName(path));
  if (cache.count(key)) return cache[key];
  auto it = set.files.find(key);
  std::shared_ptr<Image> img;
  if (it != set.files.end()) img = decodeImage(it->second.data, it->second.name);
  if (!img && std::find(out.stats.missing.begin(), out.stats.missing.end(), baseName(path)) == out.stats.missing.end()) out.stats.missing.push_back(baseName(path));
  return cache[key] = img;
}

// ---------------------------------------------------------------- FBX
static bool loadFBX(const FileSet& set, const FileEntry& f, std::map<std::string, Bucket>& buckets, Imported& out, std::string& err) {
  ufbx_load_opts o{}; o.target_axes = ufbx_axes_right_handed_y_up; o.generate_missing_normals = false; o.ignore_animation = true;
  ufbx_error e; ufbx_scene* sc = ufbx_load_memory(f.data.data(), f.data.size(), &o, &e);
  if (!sc) { err = std::string("FBX: ") + e.description.data; return false; }
  std::map<std::string, std::shared_ptr<Image>> cache;
  std::vector<u32> tri;
  for (size_t ni = 0; ni < sc->nodes.count; ni++) {
    ufbx_node* node = sc->nodes.data[ni]; ufbx_mesh* mesh = node->mesh; if (!mesh || !mesh->num_faces) continue;
    out.stats.meshes++;
    ufbx_matrix g2w = node->geometry_to_world, nm = ufbx_matrix_for_normals(&g2w);
    tri.resize(mesh->max_face_triangles * 3);
    for (size_t fi = 0; fi < mesh->faces.count; fi++) {
      ufbx_face face = mesh->faces.data[fi];
      u32 nt = ufbx_triangulate_face(tri.data(), tri.size(), mesh, face); if (!nt) continue;
      u32 mi = mesh->face_material.count ? mesh->face_material.data[fi] : 0;
      ufbx_material* mat = mi < node->materials.count ? node->materials.data[mi] : mi < mesh->materials.count ? mesh->materials.data[mi] : nullptr;
      ufbx_texture* tex = nullptr;
      if (mat) { tex = mat->fbx.diffuse_color.texture; if (!tex) tex = mat->pbr.base_color.texture; }
      if (tex && tex->type != UFBX_TEXTURE_FILE && tex->file_textures.count) tex = tex->file_textures.data[0];
      std::string key; std::shared_ptr<Image> img;
      if (tex) {
        std::string fn = tex->relative_filename.length ? tex->relative_filename.data : tex->filename.data;
        key = "tex:" + lower(baseName(fn.empty() ? tex->name.data : fn));
        if (!buckets.count(key)) {
          if (tex->content.size) { std::vector<u8> d((const u8*)tex->content.data, (const u8*)tex->content.data + tex->content.size); img = decodeImage(d, fn); }
          if (!img) img = findImage(set, cache, fn.empty() ? std::string(tex->name.data) : fn, out);
          if (!img) key.clear();
        }
      }
      ufbx_vec4 col{ 0.8, 0.8, 0.8, 1 }; if (mat) { if (mat->fbx.diffuse_color.has_value) col = mat->fbx.diffuse_color.value_vec4; else if (mat->pbr.base_color.has_value) col = mat->pbr.base_color.value_vec4; }
      if (key.empty()) key = strf("col:%02x%02x%02x", (int)(col.x * 255), (int)(col.y * 255), (int)(col.z * 255));
      Bucket& b = buckets[key];
      if (b.P.empty()) { b.name = mat ? mat->name.data : node->name.data; b.color[0] = (float)col.x; b.color[1] = (float)col.y; b.color[2] = (float)col.z; if (img) { b.img = img; b.hasTex = true; } }
      if (!mesh->vertex_normal.exists) b.hasN = false;
      for (u32 k = 0; k < nt * 3; k++) {
        u32 ix = tri[k];
        ufbx_vec3 p = ufbx_transform_position(&g2w, ufbx_get_vertex_vec3(&mesh->vertex_position, ix));
        b.P.insert(b.P.end(), { (float)p.x, (float)p.y, (float)p.z });
        if (mesh->vertex_normal.exists) { ufbx_vec3 n = ufbx_transform_direction(&nm, ufbx_get_vertex_vec3(&mesh->vertex_normal, ix)); V3 v = norm({ (float)n.x, (float)n.y, (float)n.z }); b.N.insert(b.N.end(), { v.x, v.y, v.z }); }
        else b.N.insert(b.N.end(), { 0, 1, 0 });
        if (b.hasTex && mesh->vertex_uv.exists) { ufbx_vec2 uv = ufbx_get_vertex_vec2(&mesh->vertex_uv, ix); b.U.insert(b.U.end(), { (float)uv.x, 1.f - (float)uv.y }); }
        else b.U.insert(b.U.end(), { 0.5f, 0.5f });
      }
    }
  }
  ufbx_free_scene(sc);
  return true;
}

// ---------------------------------------------------------------- glTF / GLB
static cgltf_result gltfRead(const cgltf_memory_options*, const cgltf_file_options* fo, const char* path, cgltf_size* size, void** data) {
  const FileSet* set = (const FileSet*)fo->user_data; std::string key = lower(baseName(path));
  for (char& c : key) if (c == '%') c = '%';
  auto it = set->files.find(key); if (it == set->files.end()) return cgltf_result_file_not_found;
  void* p = std::malloc(it->second.data.size()); std::memcpy(p, it->second.data.data(), it->second.data.size());
  *size = it->second.data.size(); *data = p; return cgltf_result_success;
}
static void gltfRelease(const cgltf_memory_options*, const cgltf_file_options*, void* data, cgltf_size) { std::free(data); }
static float srgb(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1 / 2.4f) - 0.055f; }
static bool loadGLTF(const FileSet& set, const FileEntry& f, std::map<std::string, Bucket>& buckets, Imported& out, std::string& err) {
  cgltf_options o{}; o.file.read = gltfRead; o.file.release = gltfRelease; o.file.user_data = (void*)&set;
  cgltf_data* d = nullptr;
  if (cgltf_parse(&o, f.data.data(), f.data.size(), &d) != cgltf_result_success) { err = "glTF: parse"; return false; }
  if (cgltf_load_buffers(&o, d, f.name.c_str()) != cgltf_result_success) { cgltf_free(d); err = "glTF: buffers"; return false; }
  std::map<const cgltf_image*, std::shared_ptr<Image>> imgs; std::map<std::string, std::shared_ptr<Image>> cache;
  auto imageOf = [&](const cgltf_image* im) -> std::shared_ptr<Image> {
    if (!im) return nullptr; if (imgs.count(im)) return imgs[im];
    std::shared_ptr<Image> r;
    if (im->buffer_view && im->buffer_view->buffer->data) { const u8* p = (const u8*)im->buffer_view->buffer->data + im->buffer_view->offset; r = decodeImage(std::vector<u8>(p, p + im->buffer_view->size), im->name ? im->name : ""); }
    else if (im->uri && !std::strncmp(im->uri, "data:", 5)) {
      const char* comma = std::strchr(im->uri, ',');
      if (comma) {
        std::string payload = comma + 1;
        while (!payload.empty() && payload.back() == '=') {
          payload.pop_back();
        }
        size_t n = (payload.size() * 3) / 4;
        if (n > 0) {
          void* buf = nullptr;
          cgltf_options oo{};
          if (cgltf_load_buffer_base64(&oo, n, payload.c_str(), &buf)
              == cgltf_result_success && buf) {
            r = decodeImage(
                std::vector<u8>((u8*)buf, (u8*)buf + n), "");
            std::free(buf);
          }
        }
      }
    } else if (im->uri) { std::string u = im->uri; cgltf_decode_uri(u.data()); u.resize(std::strlen(u.c_str())); r = findImage(set, cache, u, out); }
    return imgs[im] = r;
  };
  for (size_t ni = 0; ni < d->nodes_count; ni++) {
    cgltf_node* node = &d->nodes[ni]; if (!node->mesh) continue;
    out.stats.meshes++;
    float W[16]; cgltf_node_transform_world(node, W);   // column-major
    auto P = [&](const float* v) { return V3{ W[0] * v[0] + W[4] * v[1] + W[8] * v[2] + W[12], W[1] * v[0] + W[5] * v[1] + W[9] * v[2] + W[13], W[2] * v[0] + W[6] * v[1] + W[10] * v[2] + W[14] }; };
    auto N = [&](const float* v) { return norm(V3{ W[0] * v[0] + W[4] * v[1] + W[8] * v[2], W[1] * v[0] + W[5] * v[1] + W[9] * v[2], W[2] * v[0] + W[6] * v[1] + W[10] * v[2] }); };
    for (size_t pi = 0; pi < node->mesh->primitives_count; pi++) {
      cgltf_primitive& pr = node->mesh->primitives[pi]; if (pr.type != cgltf_primitive_type_triangles) continue;
      const cgltf_accessor *ap = nullptr, *an = nullptr, *at = nullptr;
      for (size_t a = 0; a < pr.attributes_count; a++) { auto& A = pr.attributes[a]; if (A.type == cgltf_attribute_type_position) ap = A.data; else if (A.type == cgltf_attribute_type_normal) an = A.data; else if (A.type == cgltf_attribute_type_texcoord && A.index == 0) at = A.data; }
      if (!ap) continue;
      const cgltf_material* mat = pr.material; std::shared_ptr<Image> img; float col[3] = { 0.8f, 0.8f, 0.8f };
      if (mat && mat->has_pbr_metallic_roughness) {
        auto& pbr = mat->pbr_metallic_roughness; for (int k = 0; k < 3; k++) col[k] = srgb(pbr.base_color_factor[k]);
        if (pbr.base_color_texture.texture) img = imageOf(pbr.base_color_texture.texture->image);
      }
      std::string key = img ? strf("tex:%p", (const void*)img.get()) : strf("col:%02x%02x%02x", (int)(col[0] * 255), (int)(col[1] * 255), (int)(col[2] * 255));
      Bucket& b = buckets[key];
      if (b.P.empty()) { b.name = mat && mat->name ? mat->name : node->name ? node->name : "part"; std::copy(col, col + 3, b.color); if (img) { b.img = img; b.hasTex = true; } }
      if (!an) b.hasN = false;
      size_t count = pr.indices ? pr.indices->count : ap->count;
      for (size_t k = 0; k < count; k++) {
        size_t ix = pr.indices ? cgltf_accessor_read_index(pr.indices, k) : k;
        float v[4] = {}; cgltf_accessor_read_float(ap, ix, v, 3); V3 p = P(v); b.P.insert(b.P.end(), { p.x, p.y, p.z });
        if (an) { float nn[3]; cgltf_accessor_read_float(an, ix, nn, 3); V3 n = N(nn); b.N.insert(b.N.end(), { n.x, n.y, n.z }); } else b.N.insert(b.N.end(), { 0, 1, 0 });
        if (b.hasTex && at) { float t[2]; cgltf_accessor_read_float(at, ix, t, 2); b.U.insert(b.U.end(), { t[0], t[1] }); } else b.U.insert(b.U.end(), { 0.5f, 0.5f });   // glTF: UV origin top-left
      }
    }
  }
  cgltf_free(d);
  return true;
}

// ---------------------------------------------------------------- OBJ + MTL
static bool loadOBJ(const FileSet& set, const FileEntry& f, std::map<std::string, Bucket>& buckets, Imported& out, std::string&) {
  std::string text(f.data.begin(), f.data.end());
  struct Mtl { float kd[3] = { 0.8f, 0.8f, 0.8f }; std::string map; };
  std::map<std::string, Mtl> mtls;
  auto parseMtl = [&](const std::string& src) {
    std::istringstream in(src); std::string line, cur;
    while (std::getline(in, line)) {
      std::istringstream l(line); std::string k; l >> k;
      if (k == "newmtl") { l >> std::ws; std::getline(l, cur); while (!cur.empty() && (cur.back() == '\r' || cur.back() == ' ')) cur.pop_back(); mtls[cur]; }
      else if (k == "Kd" && !cur.empty()) { auto& m = mtls[cur]; l >> m.kd[0] >> m.kd[1] >> m.kd[2]; }
      else if (k == "map_Kd" && !cur.empty()) { std::string rest; std::getline(l, rest); while (!rest.empty() && (rest.back() == '\r' || rest.back() == ' ')) rest.pop_back(); size_t s = rest.find_last_of(' '); mtls[cur].map = s == std::string::npos ? rest : rest.substr(s + 1); if (mtls[cur].map.empty()) mtls[cur].map = rest; }
    }
  };
  { std::istringstream in(text); std::string line; std::string lib;
    while (std::getline(in, line)) if (!line.compare(0, 6, "mtllib")) { lib = line.substr(6); while (!lib.empty() && (lib.back() == '\r' || lib.back() == ' ')) lib.pop_back(); while (!lib.empty() && lib[0] == ' ') lib.erase(0, 1); break; }
    const FileEntry* m = nullptr;
    if (!lib.empty()) { auto it = set.files.find(lower(baseName(lib))); if (it != set.files.end()) m = &it->second; }
    if (!m) for (auto& [k, e] : set.files) if (endsWith(e.name, ".mtl")) { m = &e; break; }
    if (m) parseMtl(std::string(m->data.begin(), m->data.end()));
  }
  std::vector<float> v, vt, vn; std::string mtl; std::map<std::string, std::shared_ptr<Image>> cache;
  std::istringstream in(text); std::string line; out.stats.meshes = 1;
  Bucket* b = nullptr;
  auto pick = [&]() {
    Mtl m = mtls.count(mtl) ? mtls[mtl] : Mtl{};
    std::shared_ptr<Image> img = m.map.empty() ? nullptr : findImage(set, cache, m.map, out);
    std::string key = img ? "tex:" + lower(baseName(m.map)) : strf("col:%02x%02x%02x", (int)(m.kd[0] * 255), (int)(m.kd[1] * 255), (int)(m.kd[2] * 255));
    b = &buckets[key];
    if (b->P.empty()) { b->name = mtl.empty() ? "part" : mtl; std::copy(m.kd, m.kd + 3, b->color); if (img) { b->img = img; b->hasTex = true; } }
  };
  while (std::getline(in, line)) {
    if (line.size() < 2) continue;
    if (line[0] == 'v' && line[1] == ' ') { float x, y, z; if (std::sscanf(line.c_str() + 2, "%f %f %f", &x, &y, &z) == 3) v.insert(v.end(), { x, y, z }); }
    else if (line[0] == 'v' && line[1] == 't') { float x = 0, y = 0; std::sscanf(line.c_str() + 3, "%f %f", &x, &y); vt.insert(vt.end(), { x, y }); }
    else if (line[0] == 'v' && line[1] == 'n') { float x, y, z; if (std::sscanf(line.c_str() + 3, "%f %f %f", &x, &y, &z) == 3) vn.insert(vn.end(), { x, y, z }); }
    else if (!line.compare(0, 6, "usemtl")) { mtl = line.substr(6); while (!mtl.empty() && (mtl.back() == '\r' || mtl.back() == ' ')) mtl.pop_back(); while (!mtl.empty() && mtl[0] == ' ') mtl.erase(0, 1); b = nullptr; }
    else if (line[0] == 'f' && line[1] == ' ') {
      if (!b) pick();
      struct C { int v, t, n; }; std::vector<C> cs; std::istringstream l(line.substr(2)); std::string tok;
      while (l >> tok) {
        C c{ 0, 0, 0 }; int k = 0; std::string part; std::istringstream ts(tok);
        while (std::getline(ts, part, '/')) { int val = part.empty() ? 0 : std::atoi(part.c_str()); if (k == 0) c.v = val; else if (k == 1) c.t = val; else c.n = val; k++; }
        auto fix = [](int i, size_t n) { return i < 0 ? (int)n + i : i - 1; };
        c.v = fix(c.v, v.size() / 3); c.t = c.t ? fix(c.t, vt.size() / 2) : -1; c.n = c.n ? fix(c.n, vn.size() / 3) : -1;
        cs.push_back(c);
      }
      for (size_t k = 1; k + 1 < cs.size(); k++) for (const C& c : { cs[0], cs[k], cs[k + 1] }) {
        if (c.v < 0 || (size_t)c.v * 3 + 2 >= v.size() + 0) { if (c.v < 0 || (size_t)c.v * 3 + 2 > v.size() - 1) { b->P.insert(b->P.end(), { 0, 0, 0 }); b->N.insert(b->N.end(), { 0, 1, 0 }); b->U.insert(b->U.end(), { 0.5f, 0.5f }); continue; } }
        b->P.insert(b->P.end(), { v[c.v * 3], v[c.v * 3 + 1], v[c.v * 3 + 2] });
        if (c.n >= 0 && (size_t)c.n * 3 + 2 < vn.size()) { V3 n = norm({ vn[c.n * 3], vn[c.n * 3 + 1], vn[c.n * 3 + 2] }); b->N.insert(b->N.end(), { n.x, n.y, n.z }); } else { b->hasN = false; b->N.insert(b->N.end(), { 0, 1, 0 }); }
        if (b->hasTex && c.t >= 0 && (size_t)c.t * 2 + 1 < vt.size()) b->U.insert(b->U.end(), { vt[c.t * 2], 1.f - vt[c.t * 2 + 1] }); else b->U.insert(b->U.end(), { 0.5f, 0.5f });
      }
    }
  }
  return true;
}

bool loadModel(const FileSet& set, const FileEntry& model, Imported& out, std::string& err) {
  out = {}; std::map<std::string, Bucket> buckets; bool ok = false;
  std::string n = lower(model.name);
  if (endsWith(n, ".fbx")) ok = loadFBX(set, model, buckets, out, err);
  else if (endsWith(n, ".glb") || endsWith(n, ".gltf")) ok = loadGLTF(set, model, buckets, out, err);
  else if (endsWith(n, ".obj")) ok = loadOBJ(set, model, buckets, out, err);
  else { err = std::string(T("Supported models: ")) + ".fbx .glb .gltf .obj"; return false; }
  if (!ok) return false;
  finish(buckets, out);
  if (out.parts.empty()) { err = T("No mesh found in {name}", { {"name", model.name} }); return false; }
  out.name = model.name.substr(0, model.name.find_last_of('.'));
  return true;
}
