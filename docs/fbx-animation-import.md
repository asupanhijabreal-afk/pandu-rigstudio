# FBX animation import status

The repository contains the uploaded animation at `data/data/animations/Capoeira (1).fbx` (651,760 bytes; Git blob `9558d3e12bf9ef191e67bcfbf870e61b233ffb79`). The existing Android build script currently copies only `rigstudio.db` into APK assets; it does not yet package the Capoeira file.

`src/fbx_anim.cpp` provides a ufbx-based sampler/retargeting function for the first animation stack, generating 30 fps app `Anim` frames for recognized humanoid targets. **This API is not yet connected to the app controls or animation playback.** The app's current `MotionRow` library and timeline have no route to invoke it. Android asset access and APK asset staging also remain to be wired into the runtime before this can be used as Capoeira playback.

No Android build was run in this environment. The Android SDK/NDK are not available through the repository editing tools. Before merging, finish the app UI integration, ensure the build script stages this FBX, and run `node build-android.mjs` with the documented Android toolchain.
