// Windows platform layer: GLFW window with OpenGL 3.3, Win32 file dialogs, %LOCALAPPDATA%\PanduRigStudio.
//   PanduRigStudio.exe [--size 1500x950] [--scale 2.6] [--touch]   (--scale / --touch: test the phone layouts on the desktop)
#ifdef _WIN32
#include "app.h"
#include "gl.h"
#include <GLFW/glfw3.h>
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "fonts.h"
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <cstdlib>

static GLFWwindow* g_win = nullptr; static bool g_touch = false; static float g_density = 1;
static std::wstring widen(const std::string& s) { if (s.empty()) return {}; int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0); std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n); return w; }
static std::string narrow(const std::wstring& w) { if (w.empty()) return {}; int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr); std::string s(n, 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr); return s; }
static std::string exeDir() { wchar_t b[MAX_PATH]; GetModuleFileNameW(nullptr, b, MAX_PATH); std::wstring w(b); return narrow(w.substr(0, w.find_last_of(L"\\/"))); }

double platTime() { return glfwGetTime(); }
FILE* platFopen(const std::string& path, const char* mode) { return _wfopen(widen(path).c_str(), widen(mode).c_str()); }
std::string platDataDir() {
  static std::string dir;
  if (dir.empty()) {
    wchar_t* p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) { dir = narrow(p) + "\\PanduRigStudio"; CoTaskMemFree(p); } else dir = exeDir();
    CreateDirectoryW(widen(dir).c_str(), nullptr);
  }
  return dir;
}
std::string platDbPath() {
  for (auto rel : { "\\data\\rigstudio.db", "\\..\\data\\rigstudio.db", "\\..\\..\\data\\rigstudio.db", "\\app\\data\\rigstudio.db" }) { std::string p = exeDir() + rel; if (GetFileAttributesW(widen(p).c_str()) != INVALID_FILE_ATTRIBUTES) return p; }
  return exeDir() + "\\data\\rigstudio.db";
}
bool platReadAsset(const std::string& name, std::vector<u8>& out, std::string& err) {
  out.clear(); err.clear();
  std::string rel = name; std::replace(rel.begin(), rel.end(), '/', '\\');
  for (const std::string& path : { exeDir() + "\\data\\data\\" + rel, exeDir() + "\\..\\data\\data\\" + rel }) {
    FILE* f = platFopen(path, "rb");
    if (!f) continue;
    if (std::fseek(f, 0, SEEK_END) != 0) { std::fclose(f); continue; }
    const long size = std::ftell(f);
    if (size <= 0 || std::fseek(f, 0, SEEK_SET) != 0) { std::fclose(f); continue; }
    out.resize((size_t)size);
    const size_t read = std::fread(out.data(), 1, out.size(), f);
    std::fclose(f);
    if (read == out.size()) return true;
    out.clear();
  }
  err = "Bundled asset not found: " + name;
  return false;
}
static const wchar_t* filterOf(FileKind k, const wchar_t*& ext) {
  switch (k) {
    case FileKind::Model: ext = L""; return L"3D models (*.fbx;*.glb;*.gltf;*.obj;*.zip)\0*.fbx;*.glb;*.gltf;*.obj;*.zip;*.mtl;*.png;*.jpg;*.jpeg;*.tga;*.dds;*.bmp;*.bin\0All files\0*.*\0";
    case FileKind::Session: ext = L"rigsession"; return L"Pandu RigStudio session (*.rigsession)\0*.rigsession\0";
    case FileKind::Anim: ext = L"json"; return L"Animation (*.anim.json;*.json)\0*.json\0";
    default: ext = L"zip"; return L"ZIP\0*.zip\0";
  }
}
void platOpen(FileKind kind, bool multi, std::function<void(const std::vector<std::string>&)> done) {
  std::vector<wchar_t> buf(65536, 0); const wchar_t* ext;
  OPENFILENAMEW o{}; o.lStructSize = sizeof o; o.hwndOwner = nullptr; o.lpstrFile = buf.data(); o.nMaxFile = (DWORD)buf.size(); o.lpstrFilter = filterOf(kind, ext);
  o.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | (multi ? OFN_ALLOWMULTISELECT : 0);
  std::vector<std::string> out;
  if (GetOpenFileNameW(&o)) {
    std::wstring dir = buf.data(); const wchar_t* p = buf.data() + dir.size() + 1;
    if (!multi || !*p) out.push_back(narrow(dir));
    else while (*p) { std::wstring f = p; out.push_back(narrow(dir + L"\\" + f)); p += f.size() + 1; }
  }
  if (!out.empty()) done(out);
}
void platSave(FileKind kind, const std::string& defName, std::function<bool(const std::string&)> write) {
  std::vector<wchar_t> buf(4096, 0); std::wstring d = widen(defName); std::copy(d.begin(), d.end(), buf.begin()); const wchar_t* ext;
  OPENFILENAMEW o{}; o.lStructSize = sizeof o; o.lpstrFile = buf.data(); o.nMaxFile = (DWORD)buf.size(); o.lpstrFilter = filterOf(kind, ext); o.lpstrDefExt = ext; o.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
  if (GetSaveFileNameW(&o)) write(narrow(buf.data()));
}
void platPump() {}
void platQuit() { glfwSetWindowShouldClose(g_win, 1); }
void platRestart() { wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH); ShellExecuteW(nullptr, L"open", exe, nullptr, nullptr, SW_SHOWNORMAL); platQuit(); }
void platShowKeyboard(bool) {}
bool platIsTouch() { return g_touch; }
bool platIsTV() { return false; }
float platDensity() { return g_density; }
std::string platName() { return "Windows"; }
void platFramebuffer(int& w, int& h) { glfwGetFramebufferSize(g_win, &w, &h); }
Gesture platTakeGesture() { return {}; }
Insets platInsets() { return {}; }   // a desktop window has no system bars inside it

static void dropCallback(GLFWwindow*, int n, const char** paths) { std::vector<std::string> f(paths, paths + n); appDrop(f); }
static void fail(const std::string& msg) { MessageBoxW(nullptr, widen(msg).c_str(), L"Pandu RigStudio", MB_ICONERROR); }

int main(int argc, char** argv) {
  std::vector<std::string> args(argv + 1, argv + argc);
  int winW = 0, winH = 0; float scale = 0;
  for (size_t i = 0; i + 1 <= args.size(); i++) {
    if (args[i] == "--size" && i + 1 < args.size()) std::sscanf(args[i + 1].c_str(), "%dx%d", &winW, &winH);
    else if (args[i] == "--scale" && i + 1 < args.size()) scale = (float)std::atof(args[i + 1].c_str());
    else if (args[i] == "--touch") g_touch = true;
  }
  if (!glfwInit()) { fail("GLFW could not start"); return 1; }
  // the Windows display scale (100 %, 125 %, 150 % …) sizes the text and the controls
  float sx = 1, sy = 1; if (GLFWmonitor* m = glfwGetPrimaryMonitor()) glfwGetMonitorContentScale(m, &sx, &sy);
  g_density = scale > 0 ? scale : std::clamp(sx, 1.f, 3.f);
  if (!winW) {
    winW = (int)(1500 * g_density); winH = (int)(950 * g_density);   // design size, scaled; clamped to the screen below
    int ax, ay, aw, ah; if (GLFWmonitor* m = glfwGetPrimaryMonitor()) { glfwGetMonitorWorkarea(m, &ax, &ay, &aw, &ah); winW = std::min(winW, aw - 40); winH = std::min(winH, ah - 60); }
  }
  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3); glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3); glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE); glfwWindowHint(GLFW_SAMPLES, 4);
  g_win = glfwCreateWindow(winW, winH, "Pandu RigStudio (alpha)", nullptr, nullptr);
  if (!g_win) { fail("OpenGL 3.3 is not available. Update the graphics driver."); return 1; }
  glfwMakeContextCurrent(g_win); glfwSwapInterval(1);
  if (!loadGL((void* (*)(const char*))glfwGetProcAddress)) { fail("OpenGL functions missing"); return 1; }
  glfwSetDropCallback(g_win, dropCallback);
  IMGUI_CHECKVERSION(); ImGui::CreateContext(); ImGuiIO& io = ImGui::GetIO(); io.IniFilename = nullptr;
  A.ui = g_density; A.touch = g_touch;
  const float fs = 16.f * A.ui;
  { std::string f = "C:\\Windows\\Fonts\\segoeui.ttf"; if (GetFileAttributesA(f.c_str()) != INVALID_FILE_ATTRIBUTES) { io.Fonts->AddFontFromFileTTF(f.c_str(), fs); ImFontConfig c; c.MergeMode = true; const char* sym = "C:\\Windows\\Fonts\\seguisym.ttf"; if (GetFileAttributesA(sym) != INVALID_FILE_ATTRIBUTES) io.Fonts->AddFontFromFileTTF(sym, fs, &c); } }
  if (io.Fonts->Fonts.empty()) io.Fonts->AddFontDefault();
  addIconFonts(io, fs);
  ImGui_ImplGlfw_InitForOpenGL(g_win, true); ImGui_ImplOpenGL3_Init("#version 330");
  std::string err; if (!appInit(args, err)) { fail(err); return 1; }
  double last = glfwGetTime();
  while (!glfwWindowShouldClose(g_win)) {
    glfwPollEvents();
    double t = glfwGetTime(), dt = std::min(0.1, t - last); last = t;
    ImGui_ImplOpenGL3_NewFrame(); ImGui_ImplGlfw_NewFrame(); ImGui::NewFrame();
    appFrame(dt);
    ImGui::Render();
    int fw, fh; glfwGetFramebufferSize(g_win, &fw, &fh);
    appRender(fw, fh);
    glfwSwapBuffers(g_win);
  }
  appShutdown();
  ImGui_ImplOpenGL3_Shutdown(); ImGui_ImplGlfw_Shutdown(); ImGui::DestroyContext(); glfwTerminate();
  return 0;
}
#endif

