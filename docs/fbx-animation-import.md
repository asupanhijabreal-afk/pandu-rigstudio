# Capoeira FBX animation

The Capoeira FBX is bundled at `data/data/animations/Capoeira (1).fbx`. The Android build stages it as `assets/animations/Capoeira (1).fbx`; the native platform layer reads that asset when Capoeira is selected.

After importing and rigging a humanoid character, select **Capoeira (FBX)** in the Motion library. The ufbx sampler maps Mixamo humanoid joints to the active template's left/right anatomy and samples the clip at 30 fps into the app's normal `Anim` frames. The shared timeline drives the skinned character; Play/Pause and Stop control playback and Stop returns to the first frame.

Build the APK with `node build-android.mjs` using the Android SDK platform 34, build-tools 34.0.0, and NDK 27.2.12479018.
