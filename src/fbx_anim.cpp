// Humanoid animation sampling and retargeting from FBX.
#include "fbx_anim.h"
#include "ufbx.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {
struct SceneDeleter { void operator()(ufbx_scene* p) const { if (p) ufbx_free_scene(p); } };
using ScenePtr = std::unique_ptr<ufbx_scene, SceneDeleter>;

std::string normalizedName(ufbx_string s) {
  std::string out;
  if (!s.data) return out;
  out.reserve(s.length);
  for (size_t i = 0; i < s.length; ++i) {
    const unsigned char c = (unsigned char)s.data[i];
    if (std::isalnum(c)) out.push_back((char)std::tolower(c));
  }
  return out;
}

bool hasAny(const std::string& s, std::initializer_list<const char*> terms) {
  for (const char* t : terms) if (s.find(t) != std::string::npos) return true;
  return false;
}

bool sideLeft(const std::string& s) {
  return hasAny(s, {"left", "lft", "_l", "l_"}) || (s.size() > 1 && s.back() == 'l');
}
bool sideRight(const std::string& s) {
  return hasAny(s, {"right", "rgt", "_r", "r_"}) || (s.size() > 1 && s.back() == 'r');
}

// Target angle bones follow the active human template's anatomical sides.
int targetBone(const std::string& s, const HumanMap& human) {
  if (s.empty() || hasAny(s, {"twist", "roll", "pole", "effector", "nub", "ikhand", "ikfoot", "finger", "thumb"})) return -1;
  const bool l = sideLeft(s), r = sideRight(s);
  if (hasAny(s, {"hips", "pelvis", "root", "hipjoint"}) && !l && !r) return 0;
  if (hasAny(s, {"spine", "chest", "torso", "upperbody"}) && !hasAny(s, {"neck", "head"})) return 7;
  if (hasAny(s, {"neck", "head"}) && !hasAny(s, {"end"})) return 8;
  if (!l && !r) return -1;
  const Side& side = l ? human.L : human.R;
  if (hasAny(s, {"thigh", "upleg", "upperleg", "femur"})) return side.hip;
  if (hasAny(s, {"calf", "shin", "lowerleg", "knee"})) return side.knee;
  if (hasAny(s, {"foot", "ankle", "toe"})) return side.ankle;
  if (hasAny(s, {"forearm", "lowerarm", "elbow"})) return side.shoulder + 2;
  if (hasAny(s, {"upperarm", "shoulder", "clavicle"}) || (hasAny(s, {"arm"}) && !hasAny(s, {"forearm", "lowerarm"}))) return side.shoulder + 1;
  if (hasAny(s, {"hand", "wrist"})) return side.shoulder + 3;
  return -1;
}

ufbx_quat quatConjugate(ufbx_quat q) {
  ufbx_quat r{};
  r.x = -q.x; r.y = -q.y; r.z = -q.z; r.w = q.w;
  return r;
}

M4 rotationMatrix(ufbx_quat q) {
  q = ufbx_quat_normalize(q);
  const float x = (float)q.x, y = (float)q.y, z = (float)q.z, w = (float)q.w;
  // Matrices in this application use row vectors and row-major storage.
  return { 1-2*(y*y+z*z), 2*(x*y+w*z), 2*(x*z-w*y), 0,
           2*(x*y-w*z), 1-2*(x*x+z*z), 2*(y*z+w*x), 0,
           2*(x*z+w*y), 2*(y*z-w*x), 1-2*(x*x+y*y), 0,
           0, 0, 0, 1 };
}

int matchScore(const std::string& name, const ufbx_node* node) {
  int score = 1;
  if (hasAny(name, {"mixamorig", "bip001", "armature"})) score += 4;
  if (hasAny(name, {"hips", "pelvis", "spine", "chest", "head", "thigh", "calf", "forearm", "upperarm", "foot", "hand"})) score += 3;
  if (node->parent && node->parent->bone) score++;
  return score;
}

M4 bindMatrix(const Fit& fit, size_t bone) {
  M4 m = ident();
  if (bone * 16 + 16 <= fit.mats.size()) std::memcpy(m.data(), fit.mats.data() + bone * 16, sizeof(float) * 16);
  return m;
}

struct MappedBone { const ufbx_node* node = nullptr; ufbx_quat rest{}; int score = -1; };
} // namespace

bool importFbxAnimation(const void* data, size_t size, const Template& target, const Fit& fit,
                        Anim& out, std::string& err, size_t maxFrames) {
  out = {};
  err.clear();
  if (!data || size == 0) { err = "FBX animation file is empty"; return false; }
  if (!target.hasHuman) { err = "FBX animation retargeting requires a recognized human template"; return false; }
  const size_t nBones = target.skel.a.size();
  if (nBones < 15 || fit.mats.size() < nBones * 16) { err = "Target rig does not have a supported human bind pose"; return false; }

  ufbx_load_opts opts = {};
  opts.file_format = UFBX_FILE_FORMAT_FBX;
  opts.ignore_geometry = true;
  opts.ignore_embedded = true;
  opts.load_external_files = false;
  ufbx_error loadError = {};
  ScenePtr scene(ufbx_load_memory(data, size, &opts, &loadError));
  if (!scene) {
    char message[512] = {};
    ufbx_format_error(message, sizeof(message), &loadError);
    err = message[0] ? message : "Could not parse FBX animation";
    return false;
  }
  if (scene->anim_stacks.count == 0 || !scene->anim_stacks.data[0]) { err = "FBX contains no animation stack"; return false; }
  const ufbx_anim_stack* stack = scene->anim_stacks.data[0];
  const ufbx_anim* anim = stack->anim ? stack->anim : scene->anim;
  if (!anim) { err = "FBX animation stack is empty"; return false; }

  std::vector<MappedBone> map(nBones);
  for (size_t i = 0; i < scene->nodes.count; ++i) {
    const ufbx_node* node = scene->nodes.data[i];
    if (!node || !node->bone) continue;
    const std::string name = normalizedName(node->name);
    const int dst = targetBone(name, target.human);
    if (dst < 0 || (size_t)dst >= nBones) continue;
    const int score = matchScore(name, node);
    MappedBone& entry = map[(size_t)dst];
    if (score > entry.score) { entry.node = node; entry.rest = node->local_transform.rotation; entry.score = score; }
  }
  size_t mapped = 0;
  for (const auto& m : map) if (m.node) ++mapped;
  if (mapped < 3 || !map[0].node || !map[7].node) {
    err = "Could not identify the hips and torso bones in the FBX animation";
    return false;
  }

  const double begin = std::min(stack->time_begin, stack->time_end);
  const double end = std::max(stack->time_begin, stack->time_end);
  const double duration = end - begin;
  if (!(duration > 0.0)) { err = "FBX animation has no duration"; return false; }
  constexpr double sampleFps = 30.0;
  maxFrames = std::max<size_t>(2, maxFrames);
  const size_t count = std::clamp<size_t>((size_t)std::ceil(duration * sampleFps) + 1, 2, maxFrames);
  out.frames.resize(count);
  out.nBones = (int)nBones;
  for (size_t fi = 0; fi < count; ++fi) {
    const double t = fi + 1 == count ? end : std::min(end, begin + (double)fi / sampleFps);
    Frame& frame = out.frames[fi];
    frame.mats.resize(nBones * 16);
    for (size_t bone = 0; bone < nBones; ++bone) {
      const M4 bind = bindMatrix(fit, bone);
      M4 pose = bind;
      if (map[bone].node) {
        const ufbx_transform current = ufbx_evaluate_transform(anim, map[bone].node, t);
        const ufbx_quat delta = ufbx_quat_mul(quatConjugate(map[bone].rest), current.rotation);
        pose = mul(bind, rotationMatrix(delta));
      }
      std::memcpy(frame.mats.data() + bone * 16, pose.data(), sizeof(float) * 16);
    }
  }
  return true;
}
