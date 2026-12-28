// PPSSPPKit: embeds the PPSSPP core in another app. GPL 2.0 or later, like PPSSPP.
//
// The services the PPSSPP core expects its frontend to provide. PSPHost.cpp implements them without
// any UI; whatever needs the platform goes through these hooks. Set them before Engine::Initialize().

#pragma once

#include <functional>
#include <string>

namespace pspkit {

struct HostHooks {
	std::string systemName = "PPSSPPKit";
	std::string languageRegion = "en_US";
	std::string documentsDir;
	std::string tempDir;
	float refreshRate = 60.0f;
	bool canJIT = false;
	std::function<void(std::function<void()>)> runOnMainThread;
};

HostHooks &Hooks();

}  // namespace pspkit

// Fills an output buffer with emulated audio (16-bit stereo). Called from the audio thread.
void NativeMix(short *audio, int numSamples, int sampleRateHz, void *userdata);
