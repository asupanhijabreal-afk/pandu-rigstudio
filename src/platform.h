// Platform layer: everything that differs between Windows (GLFW, Win32 dialogs) and Android (NativeActivity, EGL,
// Storage Access Framework). The app (main.cpp and the modules) only talks to these functions.
//   plat_win.cpp      Windows: GLFW window + OpenGL 3.3, GetOpenFileName / GetSaveFileName, %LOCALAPPDATA%\PanduRigStudio
//   plat_android.cpp  Android: NativeActivity + EGL + OpenGL ES 3.0, the system file picker (RigActivity.java), app storage
#pragma once
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

enum class FileKind { Model, Session, Anim, Zip };

double platTime();                                      // seconds, monotonic
FILE* platFopen(const std::string& path, const char* mode);   // UTF-8 path
std::string platDataDir();                              // settings, session, anim autosave (created)
std::string platDbPath();                               // rigstudio.db
bool platReadAsset(const std::string& name, std::vector<u8>& out, std::string& err); // read a bundled, read-only asset
// open files: the callback runs later on the main thread (Android: after the system picker; files are copied into the
// app cache first). An empty list = cancelled.
void platOpen(FileKind kind, bool multi, std::function<void(const std::vector<std::string>&)> done);
// save a file: write() gets a local path to write to. Windows: the path the user chose. Android: a cache file that is
// copied to the place the user chose afterwards. write() returns false on failure.
void platSave(FileKind kind, const std::string& defName, std::function<bool(const std::string& path)> write);
void platPump();                                        // runs finished picker callbacks (main loop)
void platQuit();
void platRestart();                                     // new empty session: start the app again
void platShowKeyboard(bool show);                       // Android soft keyboard
bool platIsTouch();
bool platIsTV();                                        // Android TV (D-pad / remote); false on Windows                                     // a touch screen is the main input
float platDensity();                                    // UI scale (1 on a normal desktop screen)
std::string platName();                                 // "Windows" / "Android"
void platFramebuffer(int& w, int& h);
// 3D view: two-finger gestures since the last frame (pinch zoom, pan, twist); consumed by the view
// safe area: the pixels taken by the status bar, navigation bar, display cutout and soft keyboard (Android); zero on Windows
struct Insets { float l = 0, t = 0, r = 0, b = 0; };
Insets platInsets();
struct Gesture { bool active = false; float zoom = 1, dx = 0, dy = 0, twist = 0, cx = 0, cy = 0; bool started = false; };
Gesture platTakeGesture();
