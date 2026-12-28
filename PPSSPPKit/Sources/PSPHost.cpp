// PPSSPPKit: embeds the PPSSPP core in another app. GPL 2.0 or later, like PPSSPP.

#include "ppsspp_config.h"

#include <cstring>

#include "Common/GPU/GraphicsContext.h"
#include "Common/Log.h"
#include "Common/System/NativeApp.h"
#include "Common/System/Request.h"
#include "Common/System/System.h"
#include "Core/Config.h"
#include "Core/ConfigValues.h"
#include "Core/HW/Display.h"
#include "Core/HW/GranularMixer.h"
#include "Core/HW/StereoResampler.h"

#include "PSPEngine.h"
#include "PSPHost.h"

namespace pspkit {

HostHooks &Hooks() {
	static HostHooks hooks;
	return hooks;
}

}  // namespace pspkit

using pspkit::Hooks;

// Parts of the frontend interface that only matter to PPSSPP's own app.
void NativeFrame(GraphicsContext *graphicsContext) {}
void NativeResized() {}
bool NativeSaveSecret(std::string_view nameOfSecret, std::string_view data) { return false; }
std::string NativeLoadSecret(std::string_view nameOfSecret) { return ""; }

std::string System_GetProperty(SystemProperty prop) {
	switch (prop) {
	case SYSPROP_NAME:
		return Hooks().systemName;
	case SYSPROP_LANGREGION:
		return Hooks().languageRegion;
	case SYSPROP_USER_DOCUMENTS_DIR:
		return Hooks().documentsDir;
	default:
		return "";
	}
}

std::vector<std::string> System_GetPropertyStringVec(SystemProperty prop) {
	if (prop == SYSPROP_TEMP_DIRS && !Hooks().tempDir.empty()) {
		return { Hooks().tempDir };
	}
	return {};
}

int64_t System_GetPropertyInt(SystemProperty prop) {
	switch (prop) {
	case SYSPROP_DEVICE_TYPE:
		return DEVICE_TYPE_MOBILE;
	case SYSPROP_DISPLAY_COUNT:
		return 1;
	case SYSPROP_AUDIO_SAMPLE_RATE:
		return 44100;
	default:
		return -1;
	}
}

float System_GetPropertyFloat(SystemProperty prop) {
	switch (prop) {
	case SYSPROP_DISPLAY_REFRESH_RATE:
		return Hooks().refreshRate;
	case SYSPROP_DISPLAY_SAFE_INSET_LEFT:
	case SYSPROP_DISPLAY_SAFE_INSET_RIGHT:
	case SYSPROP_DISPLAY_SAFE_INSET_TOP:
	case SYSPROP_DISPLAY_SAFE_INSET_BOTTOM:
		// The host lays out the view, so all of it is usable.
		return 0.0f;
	default:
		return -1.0f;
	}
}

bool System_GetPropertyBool(SystemProperty prop) {
	switch (prop) {
	case SYSPROP_CAN_JIT:
		return Hooks().canJIT;
	default:
		// This includes SYSPROP_HAS_TEXT_INPUT_DIALOG, which makes games that ask for text use the
		// PSP's own on-screen keyboard, drawn into the game's picture.
		return false;
	}
}

void System_Notify(SystemNotification notification) {}

void System_PostUIMessage(UIMessage message, std::string_view param) {
	pspkit::Engine::Get().QueueUIMessage(message);
}

void System_RunOnMainThread(std::function<void()> func) {
	if (Hooks().runOnMainThread) {
		Hooks().runOnMainThread(std::move(func));
	}
}

void System_LaunchUrl(LaunchUrlType urlType, std::string_view url) {}
std::vector<std::string> System_GetCameraDeviceList() { return {}; }
bool System_AudioRecordingIsAvailable() { return false; }
void System_AskForPermission(SystemPermission permission) {}
PermissionStatus System_GetPermissionStatus(SystemPermission permission) { return PERMISSION_STATUS_GRANTED; }

bool System_MakeRequest(SystemRequestType type, int requestId, const std::string &param1, const std::string &param2, int64_t param3, int64_t param4) {
	// Dialogs, sharing, the camera and so on belong to the host. The core copes with a refusal.
	return false;
}

// Audio. The emulation thread pushes at the PSP's rate, the device pulls at its own.
static StereoResampler g_resampler;
static GranularMixer g_granular;

static bool UseGranular() {
	return g_Config.iAudioPlaybackMode == (int)AudioSyncMode::GRANULAR;
}

void NativeMix(short *audio, int numSamples, int sampleRateHz, void *userdata) {
	if (UseGranular()) {
		float vps, fpsEstimate, actualFps;
		__DisplayGetFPS(&vps, &fpsEstimate, &actualFps);
		g_granular.Mix(audio, numSamples, sampleRateHz, fpsEstimate);
	} else {
		g_resampler.Mix(audio, numSamples, false, sampleRateHz);
	}
}

void System_AudioPushSamples(const int32_t *audio, int numSamples, float volume) {
	if (!audio) {
		g_resampler.Clear();
	} else if (UseGranular()) {
		g_granular.PushSamples(audio, numSamples, volume);
	} else {
		g_resampler.PushSamples(audio, numSamples, volume);
	}
}

void System_AudioClear() {
	g_resampler.Clear();
}

void System_AudioGetDebugStats(char *buf, size_t bufSize) {
	if (!buf) {
		g_resampler.ResetStatCounters();
		g_granular.ResetStatCounters();
	} else if (UseGranular()) {
		g_granular.GetAudioDebugStats(buf, bufSize);
	} else {
		g_resampler.GetAudioDebugStats(buf, bufSize);
	}
}
