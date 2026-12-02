// Application state shared by the modules (main.cpp: workflow and UI, wp.cpp: weight paint).
#pragma once
#include "core.h"
#include "i18n.h"
#include "data.h"
#include "model.h"
#include "autorig.h"
#include "render.h"
#include "platform.h"
#include <atomic>
#include <mutex>
#include <optional>
#include <thread>

enum class Stage { Empty, Markers, Joints, Rigged };
struct RigResult { std::vector<V3> joints; Fit fit; std::vector<std::vector<u16>> slots; std::vector<Weights> weights; std::string err; double ms = 0; };

// ---- weight paint (wp.cpp)
struct WPEdit { int pi; u32 v; u16 b0[4], b1[4]; float w0[4], w1[4]; };
struct WPState {
  bool on = false, tpose = false, labels = true, showCap = true, both = true;
  int bone = -1, ver = 0; std::string mode = "add", grad = "root", apply = "set", preset;
  float radius = 0.025f, strength = 0.5f, cap = 0.12f, zone = 0.25f, amount = 1;
  std::vector<std::vector<WPEdit>> undo, redo;
  std::map<long long, WPEdit> stroke; bool painting = false;
  bool navOnly = false, orbitDrag = false; int labelPress = -1;
  bool through = false; std::set<int> locked;   // through: the brush paints every layer along the view ray; locked: bones whose areas are protected   // labelPress: the bone label under a finger (selected on a tap)   // touch: âœ‹ view only; a finger that started beside the model turns the view
  std::vector<Segment> segs;                         // bind-space bone segments (of the current rig)
  std::vector<std::vector<float>> clip; int clipBone = -1, clipSide = 0; std::string clipName;
  std::vector<std::vector<V3>> posed; std::vector<M4> posedFor; // CPU-posed positions (brush) and the palette they belong to
  bool hasHit = false; V3 hit; float cursorPx = 0;
  std::string stat;
  Camera cam2; bool cam2Framed = false; float rx = 0, ry = 0, rw = 0, rh = 0; bool hover2 = false; int vclip[4] = {};   // the pose-check view (T-pose split)
};

struct App {
  Renderer R; float ui = 1; bool touch = false; int layout = 0;   // ui: UI scale; layout 0 desktop, 1 phone portrait, 2 phone landscape
  int pane = 0; bool viewFull = false, hideLeft = false, hideRight = false; Gesture gesture;
  int sheet = -1; float sheetFrac = 0.45f; int layoutPref = 0;   // phone: the open panel (-1 closed) and its height; layoutPref (settings): 0 automatic, 1 phone, 2 tablet, 3 desktop
  bool sheetMini = false; int hud = -1, wheel = -2;   // hud: the tool whose bar floats over the view; wheel: -2 closed, -1 the tools, n the quick tasks of tool n
  bool navFree = false; int navPress = -1;   // navFree: the axis gizmo only turns the view (no snapping to X / Y / Z)
    // phone: the open bottom sheet (tool index, -1 = closed) and its height (fraction of the screen)   // phone: pane 0 steps, 1 library; Ã¢â€¡â€¢ 3D; hidden side columns
  Camera cam; Database db; std::string dbErr;
  // model
  FileSet files; int modelIndex = 0; Imported imported; bool hasModel = false; std::string modelInfo, faceInfo;
  Place place; Placed placed; Bounds tb; std::vector<GpuMesh> meshes;
  // template
  int groupIdx = 0; int tplId = 0; char tplFilter[64] = ""; std::unique_ptr<Template> T;
  // stage
  Stage stage = Stage::Empty; Markers markers; std::string active; bool symmetry = true, hideMarkers = false;
  std::vector<V3> joints, autoJoints; std::set<int> sel;
  // rig
  bool soft = true; int smooth = 2; bool rigged = false; Fit fit; std::vector<std::vector<u16>> slots; std::vector<Weights> weights; std::vector<M4> bindInv; int rigId = 0;
  // motion
  const MotionRow* motion = nullptr; std::string animationName; Anim anim; bool hasAnim = false, playing = false; int frame = 0; double frameAcc = 0; float fps = 55;
  // view
  bool showBones = true, ghost = true, boneColours = false;
  // background work
  std::thread worker; std::atomic<bool> busy{ false }; std::mutex mu; std::string busyLabel, busyStep, toastText; double busyT0 = 0, toastT = 0; bool toastBad = false;
  std::optional<RigResult> rigDone;
  // library
  char search[128] = ""; std::set<std::string> kinds; bool onlyTemplate = true; std::vector<const MotionRow*> list; bool listDirty = true; std::map<std::string, int> testIdx;
  // viewport
  float vx = 0, vy = 0, vw = 1, vh = 1; bool vpHover = false;
  struct Drag { int kind = 0; std::string marker; V3 planeP, planeN; std::map<int, V3> from; V3 start; } drag; bool dragging = false;
  WPState wp; int tab = 0; bool autoOrtho = false, moveTool = false; int navHover = -1; bool navDrag = false; int moveAxis = -1, moveHover = -1; float moveLastX = 0, moveLastY = 0;   // 0 Auto-Rig, 1 Anim Creator
  double now() const { return platTime(); }
  void toast(const std::string& s, bool bad = false) { std::lock_guard<std::mutex> l(mu); toastText = s; toastT = now(); toastBad = bad; }
};
extern App A;

inline V3 toView(V3 p) { return { p.x, p.y, -p.z }; }
inline V3 fromView(V3 p) { return { p.x, p.y, -p.z }; }
inline u32 abgr(u32 rgb, u8 a = 255) { return (u32)a << 24 | (rgb & 255) << 16 | (rgb & 0xff00) | (rgb >> 16 & 255); }
std::vector<M4> currentPalette();          // pose of the shown frame (or the bind pose)
std::vector<M4> skinOf(const std::vector<M4>& pal);   // bind -> pose matrices for the GPU
void frameModel(bool front);
bool playMotion(const MotionRow& m);
bool playCapoeira();

// weight paint
void wpReset();                            // a new rig
void wpPanel();                            // section 5 of the left panel
bool wpActive();
bool wpViewportInput(float mx, float my);  // true: the brush used the mouse
void wpDrawOverlay(std::vector<LineVert>& lines);   // capsule
void wpDrawLabels(float left, float top);  // bone points + names (ImGui foreground)
void wpKeys();
bool wpMainShowsBind();                    // T-pose: the main view shows the bind pose
void wpDrawSecond();                       // the pose-check view (after the main scene)
void wpSecondPanel(float width);           // reserves the area in the right panel
void boneColoursRefresh();
void wpAuto(const std::string& actions, const std::string& log);
void wpTick(); bool wpBusy(); void wpSetPaint(bool on); bool& wpNavOnly(); bool& wpThrough(); void wpLockOthers(); void wpUnlockAll(); int wpLockedCount(); bool wpPainting(); void wpUndoRedo(bool redo); bool wpCanUndo(bool redo);
void wpCancelRecentStroke();               // touch: a second finger came right after the first
bool exportZip(const std::string& path, const std::string& format, bool animation, std::string& summary, const std::string& motionName = "");
// Anim Creator (ac.cpp)
bool acReady(); std::vector<M4> acPalette(); void acTick(double dt); void acLeftPanel(); void acRightPanel(); void acTimeline(); void acKeys();
bool acViewportInput(float mx, float my); void acSection(int s); int acKeyCount(); void acKeyNow(); void acUndoRedo(bool redo); bool acCanUndo(bool redo); std::string acSelName(); void acSetTool(int t); int acTool(); void acDrawOverlay(std::vector<LineVert>& lines, std::vector<LineVert>& pts); std::string acInfo(); std::string acModalText();
void acAuto(const std::string& actions, const std::string& log);
// workflow (main.cpp)
bool loadTemplate(int id); void doPlace(); bool openModel(int index); bool openFiles(const std::vector<std::string>& paths); void startAutoRig(); void finishRig(RigResult& r); void restPose();
// weight paint settings for the session (wp.cpp)
struct Json; Json wpJson(); void wpApply(const Json& j);
// session (session.cpp)
void sessStart(); void sessTick(); void sessSave(bool heavyToo); void sessWindow(); void sessOpenWindow(); void sessAuto(const std::string& actions, const std::string& log);
// ui helpers (main.cpp)
bool Primary(const char* label, float w = 0);
void Hint(const std::string& s);
bool Toggle(const char* label, bool on);
void Flow(const char* nextLabel, float extra = 0);   // SameLine() when the next button still fits, else a new row (narrow screens)
inline float px(float v) { return v * A.ui; }          // design pixels -> screen pixels
// app entry points (main.cpp), called by the platform layer
bool appInit(const std::vector<std::string>& args, std::string& err);
void appFrame(double dt);          // between ImGui::NewFrame() and ImGui::Render()
void appRender(int fbW, int fbH);  // after ImGui::Render(): the 3D view, ImGui, the pose-check view
void appShutdown();
void appDrop(const std::vector<std::string>& paths);
void appStyle();                   // colours and sizes (after the platform loaded the fonts and set A.ui)
