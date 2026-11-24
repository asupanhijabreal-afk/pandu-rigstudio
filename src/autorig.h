// Auto-rig: template, model placement, markers, joint fitting,
// bind pose, skinning (one bone per vertex), smooth weights (4 bones per vertex, joints, cloth, diffusion).
#pragma once
#include "core.h"
#include "data.h"
#include "model.h"
#include <map>
#include <set>

struct Bounds { V3 min, max, size, center; };
Bounds bounds(const std::vector<Part>& parts);
Bounds bounds(const std::vector<V3>& pts);

struct Side { int hip, knee, ankle, shoulder, elbow, wrist; };
struct HumanMap { int hips = 0, neck = 7; Side L{}, R{}; };

struct Template {
  int id = 0; std::string name, kind;
  Skel skel; std::vector<M4> restPal; std::vector<V3> joints;
  V3 min, max, size, center, jcenter;
  bool hasHuman = false; HumanMap human;
  std::vector<std::string> namesP, namesA;
  std::vector<int> ofA, ofP;   // ofA[j] = P owning A j, ofP[i] = A owning P i
  std::vector<int> mirror;     // left/right partner of every joint, -1 = none
  std::set<int> suggested;     // motions made for this template
};
Template templateFrom(const TemplateData& d, const std::string& shownName);
void boneNames(Template& T);   // after a language change

// ---- placement
struct Place { float rotY = 0, rotX = 0; bool autoScale = true; float scale = 1; bool autoFace = true; bool hasOffset = false; V3 offset; };
struct Placed { std::vector<Part> parts; float scale = 1; bool flipped = false; };
Placed placeParts(const std::vector<Part>& raw, const Template* T, const Place& p);

// ---- markers
struct MarkerDef { const char* id; const char* label; u32 color; const char* mirror; int joint; /* joint: -1 for the 8 main markers */ };
extern const std::vector<MarkerDef> HUMAN_MARKERS;   // chin, wrists, elbows, knees, groin
extern const std::vector<MarkerDef> HUMAN_EXTRA;     // optional: root, shoulders, hips, ankles
int extraJoint(const HumanMap& H, const std::string& id);
using Markers = std::map<std::string, V3>;
Markers guessMarkers(const std::vector<Part>& parts, const Bounds& tb);

// ---- joints
using DepthProbe = std::function<float(float x, float y, float zEst)>;
DepthProbe depthProbe(const std::vector<Part>& parts);
std::vector<V3> fitHuman(const Template& T, const Markers& markers, const Bounds& tb, const DepthProbe* probe, std::string& err);
std::vector<V3> fitBox(const Template& T, const Bounds& tb);
std::vector<V3> centreDepth(const std::vector<V3>& J, const DepthProbe& probe);

// ---- bind pose
struct Fit { Skel skel; std::vector<float> mats; std::vector<M4> pal; };
Fit fitBind(const Template& T, const std::vector<V3>& J, const std::vector<char>* known = nullptr, float scale = 1);

// ---- skinning
struct Segment { int slot, j, parent; V3 a, b, dir; float len; bool leaf = false; };
std::vector<Segment> segments(const Template& T, const Fit& fit, float height);
float segDist(V3 p, const Segment& s, V3* q = nullptr);
std::vector<std::vector<u16>> skinSlots(const Template& T, const Fit& fit, const std::vector<Part>& parts, int smooth, float scale);
struct Weights { std::vector<u16> b; std::vector<float> w; };   // 4 influences per vertex
struct ClothOpts { bool on = true; float lo = 1.3f, span = 1, pel0 = 0.2f, pel1 = 0.6f, armFar = 1.2f, armSpan = 0.8f, armU = 0.5f; };
std::vector<Weights> skinWeights(const Template& T, const Fit& fit, const std::vector<Part>& parts, const std::vector<std::vector<u16>>& slots, float scale, const ClothOpts& cloth = {});
std::vector<Weights> rigidWeights(const std::vector<std::vector<u16>>& slots);
void normaliseOrder(Weights& w, size_t v);   // dominant influence first
std::array<float, 3> slotColor(int s);
