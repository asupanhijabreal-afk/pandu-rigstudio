// Humanoid animation sampling from FBX using the bundled ufbx parser.
#pragma once
#include "autorig.h"

// Parse the first FBX animation stack and retarget common humanoid bone names to a
// recognized RigStudio human template. The output uses the same angle-bone matrix
// layout as database motions and is sampled at 30 frames per second.
bool importFbxAnimation(const void* data, size_t size, const Template& target, const Fit& fit,
                        Anim& out, std::string& err, size_t maxFrames = 1200);
