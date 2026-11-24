// Model import: loose files or .zip archives; .fbx (ufbx), .glb/.gltf
// (cgltf), .obj + .mtl; textures png/jpg/tga/bmp/gif (stb_image) and dds. Triangles are grouped by texture (or colour)
// into parts, in left-handed coordinates (the right-handed Y-up result with Z mirrored).
#pragma once
#include "core.h"
#include <map>
#include <memory>

struct Image { std::vector<u8> rgba; int w = 0, h = 0; };
struct Part {
  std::string name;
  std::vector<V3> pos, nor;
  std::vector<float> uv;        // 2 per vertex, v down (top row of the image first)
  std::vector<u32> index;
  std::shared_ptr<Image> img;   // never null (a small solid image for untextured parts)
  size_t nv() const { return pos.size(); }
  size_t nf() const { return index.size() / 3; }
};
struct FileEntry { std::string name, path; std::vector<u8> data; };
struct FileSet {
  std::map<std::string, FileEntry> files;   // key: lower-case base name
  std::vector<const FileEntry*> models;     // best first (.fbx .glb .gltf .obj, then the largest)
  std::vector<std::string> sources;         // the files the user chose (for the session)
};
struct ImportStats { int meshes = 0, textures = 0; size_t nv = 0, nf = 0; std::vector<std::string> missing; };
struct Imported { std::string name; std::vector<Part> parts; ImportStats stats; };

bool collectFiles(const std::vector<std::string>& paths, FileSet& out, std::string& err);
bool loadModel(const FileSet& set, const FileEntry& model, Imported& out, std::string& err);
std::shared_ptr<Image> decodeImage(const std::vector<u8>& data, const std::string& name);
std::shared_ptr<Image> solidImage(float r, float g, float b);
