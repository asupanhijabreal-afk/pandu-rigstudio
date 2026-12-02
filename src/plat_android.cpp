// Android platform layer: NativeActivity (android_native_app_glue) + EGL + OpenGL ES 3.0.
//   input    one finger = the mouse of the desktop version (tap = click, drag = drag); two fingers = Gesture
//            (pinch zoom, pan, twist) for the 3D views; Back = Escape (twice on the main screen: quit)
//   files    the system file picker and "save as" (Storage Access Framework) through RigActivity.java; picked
//            files are copied into the app storage first, saved files are written there and copied out
//   data     rigstudio.db ships in the APK (assets, stored) and is copied to the app storage on the first start
#ifdef __ANDROID__
#include "app.h"
#include "gl.h"
#include "fonts.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_opengl3.h"
#include <android_native_app_glue.h>
#include <android/log.h>
#include <android/asset_manager.h>
#include <sys/system_properties.h>
#include <EGL/egl.h>
#include <jni.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>
#include <cfloat>
#include <map>
#include <mutex>
#include <deque>
#include <atomic>
#include <thread>
#include <limits>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RigStudio", __VA_ARGS__)
extern int g_rsExp;   // render.cpp: performance experiments
static int propInt(const char* name, int def) { char v[PROP_VALUE_MAX] = {}; return __system_property_get(name, v) > 0 ? std::atoi(v) : def; }
static android_app* g_app = nullptr;
static EGLDisplay g_dpy = EGL_NO_DISPLAY; static EGLSurface g_surf = EGL_NO_SURFACE; static EGLContext g_ctx = EGL_NO_CONTEXT; static EGLConfig g_cfg = nullptr;
static bool g_started = false, g_quit = false, g_kbd = false, g_dropFocus = false; static float g_density = 2;
static int g_phase = 0; static std::atomic<int> g_copied{ 0 }; static std::atomic<bool> g_copyDone{ false }; static std::thread g_copier;   // 0 nothing, 1 copying the database, 2 running
static std::string g_files;   // internal storage (getFilesDir)

double platTime() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
FILE* platFopen(const std::string& path, const char* mode) { return std::fopen(path.c_str(), mode); }
static void mkdirs(const std::string& d) { std::string p; for (size_t i = 0; i < d.size(); i++) { p += d[i]; if ((d[i] == '/' && i) || i + 1 == d.size()) mkdir(p.c_str(), 0700); } }
std::string platDataDir() { return g_files; }
std::string platDbPath() { return g_files + "/rigstudio.db"; }
bool platReadAsset(const std::string& name, std::vector<u8>& out, std::string& err) {
  out.clear(); err.clear();
  AAsset* asset = AAssetManager_open(g_app->activity->assetManager, name.c_str(), AASSET_MODE_STREAMING);
  if (!asset) { err = "Bundled asset not found: " + name; return false; }
  const off64_t size = AAsset_getLength64(asset);
  if (size <= 0 || (uint64_t)size > (uint64_t)std::numeric_limits<size_t>::max()) {
    AAsset_close(asset); err = "Bundled asset is empty or too large: " + name; return false;
  }
  out.resize((size_t)size);
  size_t done = 0;
  while (done < out.size()) {
    const size_t want = std::min<size_t>(out.size() - done, 1 << 20);
    const int n = AAsset_read(asset, out.data() + done, want);
    if (n <= 0) break;
    done += (size_t)n;
  }
  AAsset_close(asset);
  if (done != out.size()) { out.clear(); err = "Could not read bundled asset: " + name; return false; }
  return true;
}
bool platIsTouch() { return true; }
static bool g_isTV = false;   // Android TV / Google TV (UI mode television): the tablet layout and D-pad navigation
bool platIsTV() { return g_isTV; }
static std::atomic<int> g_inL{ 0 }, g_inT{ 0 }, g_inR{ 0 }, g_inB{ 0 };   // safe-area insets in px (Java UI thread -> main thread)
Insets platInsets() { Insets i; i.l = (float)g_inL; i.t = (float)g_inT; i.r = (float)g_inR; i.b = (float)g_inB; return i; }
float platDensity() { return g_density; }
std::string platName() { return "Android"; }
void platFramebuffer(int& w, int& h) { w = g_app && g_app->window ? ANativeWindow_getWidth(g_app->window) : 1; h = g_app && g_app->window ? ANativeWindow_getHeight(g_app->window) : 1; }
void platQuit() { g_quit = true; if (g_app) ANativeActivity_finish(g_app->activity); }

// ---------------------------------------------------------------- Java (RigActivity)
static JNIEnv* env() { JNIEnv* e = nullptr; g_app->activity->vm->AttachCurrentThread(&e, nullptr); return e; }
static void callJava(const char* name, const char* sig, ...) {
  JNIEnv* e = env(); jobject act = g_app->activity->clazz; jclass c = e->GetObjectClass(act); jmethodID m = e->GetMethodID(c, name, sig);
  if (!m) { e->ExceptionClear(); LOGI("missing Java method %s", name); return; }
  va_list ap; va_start(ap, sig); e->CallVoidMethodV(act, m, ap); va_end(ap);
  if (e->ExceptionCheck()) { e->ExceptionDescribe(); e->ExceptionClear(); }
  e->DeleteLocalRef(c);
}
void platShowKeyboard(bool show) { if (show != g_kbd) { g_kbd = show; callJava("showKeyboard", "(Z)V", (jboolean)show); } }
void platRestart() { callJava("restartApp", "()V"); }
static int unicodeOf(int action, int key, int meta) {
  JNIEnv* e = env(); jclass c = e->FindClass("android/view/KeyEvent"); jmethodID ctor = e->GetMethodID(c, "<init>", "(II)V"), get = e->GetMethodID(c, "getUnicodeChar", "(I)I");
  jobject ev = e->NewObject(c, ctor, action, key); int u = e->CallIntMethod(ev, get, meta); e->DeleteLocalRef(ev); e->DeleteLocalRef(c); return u;
}

// requests waiting for the picker; their callbacks run on the main thread (platPump)
static std::mutex g_mu; static std::deque<std::function<void()>> g_jobs; static int g_nextReq = 100;
static std::map<int, std::function<void(const std::vector<std::string>&)>> g_open;
static std::map<int, std::pair<std::string, std::function<bool(const std::string&)>>> g_save;   // req -> (cache file, writer)
static const char* mimeOf(FileKind k) { return k == FileKind::Zip ? "application/zip" : k == FileKind::Anim ? "application/json" : "application/octet-stream"; }
void platOpen(FileKind kind, bool multi, std::function<void(const std::vector<std::string>&)> done) {
  int req; { std::lock_guard<std::mutex> l(g_mu); req = g_nextReq++; g_open[req] = std::move(done); }
  callJava("openDocument", "(IIZ)V", (jint)req, (jint)kind, (jboolean)multi);
}
void platSave(FileKind kind, const std::string& defName, std::function<bool(const std::string&)> write) {
  int req; std::string tmp = g_files + "/export"; mkdirs(tmp); tmp += "/" + defName;
  { std::lock_guard<std::mutex> l(g_mu); req = g_nextReq++; g_save[req] = { tmp, std::move(write) }; }
  JNIEnv* e = env(); jstring n = e->NewStringUTF(defName.c_str()), m = e->NewStringUTF(mimeOf(kind));
  callJava("createDocument", "(ILjava/lang/String;Ljava/lang/String;)V", (jint)req, n, m); e->DeleteLocalRef(n); e->DeleteLocalRef(m);
}
void platPump() {
  std::deque<std::function<void()>> jobs; { std::lock_guard<std::mutex> l(g_mu); jobs.swap(g_jobs); }
  for (auto& j : jobs) j();
}
extern "C" {
// picked files, already copied into the app storage (Java thread)
JNIEXPORT void JNICALL Java_com_rigstudio_app_RigActivity_nativeFiles(JNIEnv* e, jclass, jint req, jobjectArray paths) {
  std::vector<std::string> out; jsize n = paths ? e->GetArrayLength(paths) : 0;
  for (jsize i = 0; i < n; i++) { jstring s = (jstring)e->GetObjectArrayElement(paths, i); const char* c = e->GetStringUTFChars(s, nullptr); out.push_back(c); e->ReleaseStringUTFChars(s, c); e->DeleteLocalRef(s); }
  std::lock_guard<std::mutex> l(g_mu); auto it = g_open.find(req); if (it == g_open.end()) return;
  auto cb = std::move(it->second); g_open.erase(it);
  g_jobs.push_back([cb, out]() { if (!out.empty()) cb(out); });
}
// the user chose where to save (uri, or empty = cancelled): write the cache file, then Java copies it there
JNIEXPORT void JNICALL Java_com_rigstudio_app_RigActivity_nativeSaveTarget(JNIEnv* e, jclass, jint req, jstring uri) {
  const char* c = uri ? e->GetStringUTFChars(uri, nullptr) : nullptr; std::string u = c ? c : ""; if (c) e->ReleaseStringUTFChars(uri, c);
  std::lock_guard<std::mutex> l(g_mu); auto it = g_save.find(req); if (it == g_save.end()) return;
  auto job = std::move(it->second); g_save.erase(it); if (u.empty()) return;
  g_jobs.push_back([job, u]() {
    if (!job.second(job.first)) return;
    JNIEnv* e2 = env(); jstring a = e2->NewStringUTF(job.first.c_str()), b = e2->NewStringUTF(u.c_str());
    callJava("copyToUri", "(Ljava/lang/String;Ljava/lang/String;)V", a, b); e2->DeleteLocalRef(a); e2->DeleteLocalRef(b);
  });
}
// soft keyboard text (InputConnection.commitText) and editing keys (Java UI thread)
JNIEXPORT void JNICALL Java_com_rigstudio_app_RigActivity_nativeText(JNIEnv* e, jclass, jstring text) {
  const char* c = e->GetStringUTFChars(text, nullptr); std::string s = c; e->ReleaseStringUTFChars(text, c);
  std::lock_guard<std::mutex> l(g_mu); g_jobs.push_back([s]() { ImGuiIO& io = ImGui::GetIO(); for (char ch : s) if (ch == '\n') { io.AddKeyEvent(ImGuiKey_Enter, true); io.AddKeyEvent(ImGuiKey_Enter, false); } io.AddInputCharactersUTF8(s.c_str()); });
}
JNIEXPORT void JNICALL Java_com_rigstudio_app_RigActivity_nativeKey(JNIEnv*, jclass, jint key) {
  std::lock_guard<std::mutex> l(g_mu); g_jobs.push_back([key]() { ImGuiIO& io = ImGui::GetIO(); ImGuiKey k = key == 67 ? ImGuiKey_Backspace : key == 66 ? ImGuiKey_Enter : key == 112 ? ImGuiKey_Delete : ImGuiKey_None; if (k != ImGuiKey_None) { io.AddKeyEvent(k, true); io.AddKeyEvent(k, false); } });
}
// system bars, cutout and keyboard (WindowInsets, Java UI thread)
JNIEXPORT void JNICALL Java_com_rigstudio_app_RigActivity_nativeInsets(JNIEnv*, jclass, jint l, jint t, jint r, jint b) { g_inL = l; g_inT = t; g_inR = r; g_inB = b; }
JNIEXPORT void JNICALL Java_com_rigstudio_app_RigActivity_nativeToast(JNIEnv* e, jclass, jstring msg, jboolean bad) {
  const char* c = e->GetStringUTFChars(msg, nullptr); std::string s = c; e->ReleaseStringUTFChars(msg, c);
  std::lock_guard<std::mutex> l(g_mu); g_jobs.push_back([s, bad]() { A.toast(T(s.c_str()), bad); });
}
}

// ---------------------------------------------------------------- touch input
struct Finger { int id; float x, y; };
static std::vector<Finger> g_fingers; static bool g_gesture = false; static Gesture g_g; static float g_pd = 0, g_pa = 0, g_px = 0, g_py = 0;
static double g_lastBack = 0;
Gesture platTakeGesture() { Gesture g = g_g; g_g.zoom = 1; g_g.dx = g_g.dy = g_g.twist = 0; g_g.started = false; return g; }
static void twoFinger(float& cx, float& cy, float& d, float& a) {
  const Finger &p = g_fingers[0], &q = g_fingers[1]; cx = (p.x + q.x) / 2; cy = (p.y + q.y) / 2; d = std::hypot(q.x - p.x, q.y - p.y); a = std::atan2(q.y - p.y, q.x - p.x);
}
static int32_t onInput(android_app*, AInputEvent* ev) {
  ImGuiIO& io = ImGui::GetIO();
  if (AInputEvent_getType(ev) == AINPUT_EVENT_TYPE_MOTION) {
    const int32_t act = AMotionEvent_getAction(ev), kind = act & AMOTION_EVENT_ACTION_MASK, idx = (act & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
    const size_t n = AMotionEvent_getPointerCount(ev);
    g_fingers.clear(); for (size_t i = 0; i < n; i++) g_fingers.push_back({ AMotionEvent_getPointerId(ev, i), AMotionEvent_getX(ev, i), AMotionEvent_getY(ev, i) });
    io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
    switch (kind) {
      case AMOTION_EVENT_ACTION_DOWN: g_gesture = false; io.AddMousePosEvent(g_fingers[0].x, g_fingers[0].y); io.AddMouseButtonEvent(0, true); break;
      case AMOTION_EVENT_ACTION_POINTER_DOWN:
        if (n >= 2 && !g_gesture) {   // a second finger: stop the one-finger action (released away from everything) and start the gesture
          g_gesture = true; io.AddMousePosEvent(-FLT_MAX, -FLT_MAX); io.AddMouseButtonEvent(0, false);
          twoFinger(g_px, g_py, g_pd, g_pa); g_g = {}; g_g.active = true; g_g.started = true; g_g.cx = g_px; g_g.cy = g_py;
        }
        break;
      case AMOTION_EVENT_ACTION_MOVE:
        if (g_gesture) {
          if (n >= 2) { float cx, cy, d, a; twoFinger(cx, cy, d, a); if (g_pd > 1 && d > 1) g_g.zoom *= d / g_pd; g_g.dx += cx - g_px; g_g.dy += cy - g_py; float t = a - g_pa; if (t > 3.14159265f) t -= 6.2831853f; if (t < -3.14159265f) t += 6.2831853f; g_g.twist += t; g_px = cx; g_py = cy; g_pd = d; g_pa = a; }
        } else io.AddMousePosEvent(g_fingers[0].x, g_fingers[0].y);
        break;
      case AMOTION_EVENT_ACTION_POINTER_UP:
        if (g_gesture && n >= 3) { g_fingers.erase(g_fingers.begin() + idx); twoFinger(g_px, g_py, g_pd, g_pa); }   // continue with the two that are left
        break;
      case AMOTION_EVENT_ACTION_UP: case AMOTION_EVENT_ACTION_CANCEL:
        if (g_gesture) { g_gesture = false; g_g.active = false; }
        else { io.AddMousePosEvent(g_fingers[0].x, g_fingers[0].y); io.AddMouseButtonEvent(0, false); }
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);   // no hover after the finger is lifted
        break;
    }
    return 1;
  }
  if (AInputEvent_getType(ev) == AINPUT_EVENT_TYPE_KEY) {
    const int32_t key = AKeyEvent_getKeyCode(ev), action = AKeyEvent_getAction(ev), meta = AKeyEvent_getMetaState(ev);
    const bool down = action == AKEY_EVENT_ACTION_DOWN;
    if (key == AKEYCODE_BACK) {
      if (!down) return 1;
      if (g_kbd) { platShowKeyboard(false); g_dropFocus = true; return 1; }   // also leave the text field, or the keyboard comes back next frame
      if (A.wheel != -2) { A.wheel = -2; return 1; }   // close the tool wheel first
      if (A.sheet >= 0) { A.sheet = -1; return 1; }   // then the open panel
      if (platTime() - g_lastBack < 2) { platQuit(); return 1; }
      g_lastBack = platTime(); io.AddKeyEvent(ImGuiKey_Escape, true); io.AddKeyEvent(ImGuiKey_Escape, false); A.toast(T("Press Back again to close RigStudio")); return 1;
    }
    static const std::map<int, ImGuiKey> K = { {AKEYCODE_DEL, ImGuiKey_Backspace}, {AKEYCODE_FORWARD_DEL, ImGuiKey_Delete}, {AKEYCODE_ENTER, ImGuiKey_Enter}, {AKEYCODE_NUMPAD_ENTER, ImGuiKey_KeypadEnter},
      {AKEYCODE_DPAD_LEFT, ImGuiKey_LeftArrow}, {AKEYCODE_DPAD_RIGHT, ImGuiKey_RightArrow}, {AKEYCODE_DPAD_UP, ImGuiKey_UpArrow}, {AKEYCODE_DPAD_DOWN, ImGuiKey_DownArrow},
      {AKEYCODE_TAB, ImGuiKey_Tab}, {AKEYCODE_ESCAPE, ImGuiKey_Escape}, {AKEYCODE_DPAD_CENTER, ImGuiKey_Space}, {AKEYCODE_BUTTON_A, ImGuiKey_Space}, {AKEYCODE_MOVE_HOME, ImGuiKey_Home}, {AKEYCODE_MOVE_END, ImGuiKey_End}, {AKEYCODE_SPACE, ImGuiKey_Space} };
    auto k = K.find(key); if (k != K.end()) io.AddKeyEvent(k->second, down);
    if (action == AKEY_EVENT_ACTION_MULTIPLE || down) { int u = unicodeOf(down ? 0 : 2, key, meta); if (u > 0 && key != AKEYCODE_DEL && key != AKEYCODE_ENTER) io.AddInputCharacter((unsigned)u); }
    return 1;
  }
  return 0;
}

// ---------------------------------------------------------------- EGL, start, frames
static bool initEgl() {
  if (g_dpy == EGL_NO_DISPLAY) {
    g_dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY); eglInitialize(g_dpy, nullptr, nullptr);
    // MSAA is off by default: 4x MSAA with ~1M triangles cost 80 ms per frame on an Adreno 618 (18 ms without).
    // To try it: adb shell setprop debug.rigstudio.msaa 1, then restart the app.
    const bool wantMsaa = propInt("debug.rigstudio.msaa", 0) != 0;
    const EGLint msaa[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_SAMPLE_BUFFERS, 1, EGL_SAMPLES, 4, EGL_NONE };
    const EGLint plain[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 16, EGL_NONE };
    EGLint n = 0; if (!wantMsaa || !eglChooseConfig(g_dpy, msaa, &g_cfg, 1, &n) || n < 1) eglChooseConfig(g_dpy, plain, &g_cfg, 1, &n);
    { EGLint s = 0; eglGetConfigAttrib(g_dpy, g_cfg, EGL_SAMPLES, &s); LOGI("EGL config: %d samples", s); }
    if (n < 1) return false;
    const EGLint ca[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    g_ctx = eglCreateContext(g_dpy, g_cfg, EGL_NO_CONTEXT, ca); if (g_ctx == EGL_NO_CONTEXT) return false;
  }
  g_surf = eglCreateWindowSurface(g_dpy, g_cfg, g_app->window, nullptr);
  return g_surf != EGL_NO_SURFACE && eglMakeCurrent(g_dpy, g_surf, g_surf, g_ctx);
}
static void dropSurface() { if (g_surf != EGL_NO_SURFACE) { eglMakeCurrent(g_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, g_ctx); eglDestroySurface(g_dpy, g_surf); g_surf = EGL_NO_SURFACE; } }
// the database is in the APK; SQLite needs a real file: copy it once per app version (size check)
static void copyDb() {
  AAsset* a = AAssetManager_open(g_app->activity->assetManager, "rigstudio.db", AASSET_MODE_STREAMING); if (!a) { LOGI("no rigstudio.db in the APK"); return; }
  const off64_t size = AAsset_getLength64(a); struct stat st{};
  if (stat(platDbPath().c_str(), &st) == 0 && st.st_size == size) { AAsset_close(a); return; }
  std::string tmp = platDbPath() + ".part"; FILE* f = std::fopen(tmp.c_str(), "wb");
  if (f) { std::vector<char> buf(1 << 20); int r; off64_t done = 0; while ((r = AAsset_read(a, buf.data(), buf.size())) > 0) { std::fwrite(buf.data(), 1, r, f); done += r; g_copied = (int)(done * 100 / std::max<off64_t>(1, size)); } std::fclose(f); std::rename(tmp.c_str(), platDbPath().c_str()); }
  AAsset_close(a);
}
static void frameOnce(const char* note) {   // a plain frame with one line of text (while preparing)
  int w, h; platFramebuffer(w, h); ImGuiIO& io = ImGui::GetIO(); io.DisplaySize = ImVec2((float)w, (float)h); io.DeltaTime = 1 / 60.f;
  ImGui_ImplOpenGL3_NewFrame(); ImGui::NewFrame();
  ImGui::GetForegroundDrawList()->AddText(ImVec2(w * 0.08f, h * 0.45f), IM_COL32(220, 226, 235, 255), note);
  ImGui::Render(); glViewport(0, 0, w, h); glClearColor(0.086f, 0.106f, 0.133f, 1); glClear(GL_COLOR_BUFFER_BIT); ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData()); eglSwapBuffers(g_dpy, g_surf);
}
static void start() {
  IMGUI_CHECKVERSION(); ImGui::CreateContext(); ImGuiIO& io = ImGui::GetIO(); io.IniFilename = nullptr;
  AConfiguration* cfg = AConfiguration_new(); AConfiguration_fromAssetManager(cfg, g_app->activity->assetManager); int dpi = AConfiguration_getDensity(cfg); g_isTV = AConfiguration_getUiModeType(cfg) == ACONFIGURATION_UI_MODE_TYPE_TELEVISION;
  LOGI("device: %s, smallest width %d dp", g_isTV ? "TV" : "phone / tablet", AConfiguration_getSmallestScreenWidthDp(cfg)); AConfiguration_delete(cfg);
  if (g_isTV) io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;   // the remote moves a focus between the controls
  g_density = dpi > 0 && dpi != ACONFIGURATION_DENSITY_NONE ? dpi / 160.f : 2.f;
  A.ui = g_density; A.touch = true;
  const float fs = 15.f * A.ui; bool ok = false;
  for (const char* f : { "/system/fonts/Roboto-Regular.ttf", "/system/fonts/NotoSans-Regular.ttf", "/system/fonts/DroidSans.ttf" }) if (access(f, R_OK) == 0) { io.Fonts->AddFontFromFileTTF(f, fs); ok = true; break; }
  if (!ok) { ImFontConfig c; c.SizePixels = fs; io.Fonts->AddFontDefault(&c); }
  { ImFontConfig c; c.MergeMode = true; for (const char* f : { "/system/fonts/NotoSansSymbols-Regular-Subsetted.ttf", "/system/fonts/NotoSansSymbols-Regular-Subsetted2.ttf" }) if (access(f, R_OK) == 0) io.Fonts->AddFontFromFileTTF(f, fs, &c); }
  addIconFonts(io, fs);
  ImGui_ImplOpenGL3_Init("#version 300 es");
  { int w, h; platFramebuffer(w, h); LOGI("start: %dx%d px, density %.2f (%d dpi), GL %s, %s, %s", w, h, g_density, dpi, (const char*)glGetString(GL_VERSION), (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VENDOR)); }
  g_started = true; g_phase = 1; g_copier = std::thread([] { copyDb(); g_copyDone = true; });
}
static void finishStart() {
  if (g_copier.joinable()) g_copier.join();
  const double t0 = platTime(); std::string err;
  if (!appInit({}, err)) { LOGI("init failed: %s", err.c_str()); A.toast(err, true); }
  else LOGI("ready in %.2f s (templates %zu, motions %zu)%s", platTime() - t0, A.db.templates.size(), A.db.motions.size(), A.dbErr.empty() ? "" : (" db error: " + A.dbErr).c_str());
  g_phase = 2;
}
static void onCmd(android_app* app, int32_t cmd) {
  switch (cmd) {
    case APP_CMD_INIT_WINDOW: if (app->window && initEgl() && !g_started) start(); break;
    case APP_CMD_TERM_WINDOW: dropSurface(); break;
    case APP_CMD_PAUSE: case APP_CMD_SAVE_STATE: case APP_CMD_STOP: if (g_phase == 2) sessSave(true); break;
    case APP_CMD_DESTROY: g_quit = true; break;
  }
}
void android_main(android_app* app) {
  g_app = app; app->onAppCmd = onCmd; app->onInputEvent = onInput;
  g_files = app->activity->internalDataPath ? app->activity->internalDataPath : "/data/local/tmp"; mkdirs(g_files);
  double last = platTime();
  while (!app->destroyRequested) {
    int events; android_poll_source* src;
    const bool visible = g_surf != EGL_NO_SURFACE;
    while (ALooper_pollOnce(visible ? 0 : -1, nullptr, &events, (void**)&src) >= 0) { if (src) src->process(app, src); if (app->destroyRequested) break; if (g_surf != EGL_NO_SURFACE && !visible) break; }
    if (app->destroyRequested) break;
    if (!g_started || g_surf == EGL_NO_SURFACE) continue;
    if (g_phase == 1) { if (g_copyDone) finishStart(); else { frameOnce((std::string(T("Preparing the database (first start)…")) + strf("  %d %%", (int)g_copied)).c_str()); continue; } }
    double t = platTime(), dt = std::min(0.1, t - last); last = t;
    int w, h; platFramebuffer(w, h); ImGuiIO& io = ImGui::GetIO(); io.DisplaySize = ImVec2((float)w, (float)h); io.DeltaTime = (float)std::max(1e-4, dt);
    const double c0 = platTime();
    ImGui_ImplOpenGL3_NewFrame(); ImGui::NewFrame();
    if (g_dropFocus) { ImGui::ClearActiveID(); g_dropFocus = false; }
    appFrame(dt);
    platShowKeyboard(io.WantTextInput);
    ImGui::Render();
    const double c1 = platTime();
    appRender(w, h);
    const double c2 = platTime();
    eglSwapBuffers(g_dpy, g_surf);
    const double c3 = platTime();
    static double sUi = 0, sRender = 0, sSwap = 0; sUi += c1 - c0; sRender += c2 - c1; sSwap += c3 - c2;
    // performance log every 5 s: frames per second and the slowest frame (adb logcat -s RigStudio)
    static double perfT0 = platTime(), worst = 0; static int frames = 0; frames++; worst = std::max(worst, dt);
    static double expT = 0; if (t - expT > 2) { expT = t; int e = propInt("debug.rigstudio.exp", 0); if (e != g_rsExp) { g_rsExp = e; LOGI("experiment %d", e); } }
    if (t - perfT0 >= 5) { LOGI("perf: %.1f fps, slowest frame %.0f ms | per frame: ui %.1f ms, render %.1f ms, swap (GPU wait) %.1f ms | %dx%d, tab %d, layout %d, pane %d, rigged %d, playing %d", frames / (t - perfT0), worst * 1000, sUi * 1000 / frames, sRender * 1000 / frames, sSwap * 1000 / frames, w, h, A.tab, A.layout, A.pane, (int)A.rigged, (int)A.playing); perfT0 = t; frames = 0; worst = 0; sUi = sRender = sSwap = 0; }
  }
  if (g_copier.joinable()) g_copier.join();
  if (g_phase == 2) appShutdown();
  if (g_started) { ImGui_ImplOpenGL3_Shutdown(); ImGui::DestroyContext(); }
  dropSurface(); if (g_ctx != EGL_NO_CONTEXT) eglDestroyContext(g_dpy, g_ctx); if (g_dpy != EGL_NO_DISPLAY) eglTerminate(g_dpy);
  // end the process too: Android keeps it alive after the activity closes (Back), and the next launch then ran a new
  // android_main over the old globals (started flags, ImGui, GL objects of a dead context) and hung on a black screen
  LOGI("activity closed: process ends");
  _exit(0);
}
#endif
