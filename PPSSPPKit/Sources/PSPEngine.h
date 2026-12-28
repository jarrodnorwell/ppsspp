// PPSSPPKit: embeds the PPSSPP core in another app. GPL 2.0 or later, like PPSSPP.
//
// The platform-independent half of the bridge. It owns the emulation thread and knows nothing about
// Objective-C, so it can be built and tested away from iOS. PSPEmulator.mm is the public face.

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "Common/GPU/GraphicsContext.h"
#include "Common/System/System.h"

struct CoreParameter;

namespace pspkit {

// The folders the host can put somewhere of its own.
enum class Folder { Games, Homebrew, Saves, SaveStates, Settings, Cheats, Textures, Plugins, Shaders, Overlays, SystemFiles, Cache };

struct EngineConfig {
	std::string assetsDir;           // Read-only files that ship with PPSSPP.
	std::string memoryStickDir;      // Saves, homebrew, settings. Becomes ms0:.
	std::string dataDir;             // Private storage outside the memory stick.
	std::string cacheDir;            // May be emptied by the system. Folder::Cache replaces it.
	std::map<Folder, std::string> folders;  // Those that aren't in their usual place on the memory stick.
	std::vector<std::string> extraGameDirs;
	int internalResolution = 0;      // 0: match the view. 1 and up: a multiple of 480x272.
};

struct GameEntry {
	std::string path;                // Pass this to Boot().
	std::string title;
	std::string gameID;              // Like ULUS10064. Generated for homebrew.
	std::string version;
	std::string region;
	std::string iconPNG;             // The bytes of ICON0.PNG, or empty.
	uint64_t sizeInBytes = 0;
	bool isHomebrew = false;
};

// In PSPFolders.cpp.
// Needs g_Config.memStickDirectory. Moves files from the memory stick to the folders that replace theirs.
bool SetUpFolders(const EngineConfig &config, std::string *error);
// Without symbolic links, for comparing.
std::string ResolvePath(const std::string &path);

// What to draw to. The layer has to outlive the SetSurface() call that replaces it.
struct Surface {
	WindowSystem system{};
	void *data1 = nullptr;
	void *data2 = nullptr;
	int pixelWidth = 0;
	int pixelHeight = 0;
	float dpiScale = 1.0f;

	bool Valid() const { return pixelWidth > 0 && pixelHeight > 0; }
};

enum class EngineState { Idle, Booting, Running };
enum class ExitReason { Stopped, GameExited, BootFailed, Crashed, GraphicsFailed };

// Called on the emulation thread. Must not call back into the engine synchronously.
struct EngineCallbacks {
	std::function<void(EngineState)> stateChanged;
	std::function<void(ExitReason, const std::string &message)> sessionEnded;
};

class Engine {
public:
	static Engine &Get();

	// Creates the folders and loads the settings. Only does its work once per process.
	bool Initialize(const EngineConfig &config, std::function<GraphicsContext *()> createGraphics, EngineCallbacks callbacks, std::string *error);
	bool IsInitialized() const { return initialized_; }

	// Where a folder is, whether it's the host's or not.
	std::string FolderPath(Folder folder) const;

	// Slow: opens every game file. Safe on any thread, also while a game runs.
	std::vector<GameEntry> ListGames() const;

	// Replaces a running game. The boot goes on in the background once there's a surface.
	// Boot() and Stop() must not run at the same time as each other.
	bool Boot(const std::string &path, std::string *error);
	void Stop();

	// Returns once the emulation thread has let go of the previous surface. An invalid one detaches.
	void SetSurface(const Surface &surface);
	void Resize(int pixelWidth, int pixelHeight, float dpiScale);

	// Pausing returns once no more GPU work will be submitted, or after timeoutSeconds.
	bool SetPaused(bool paused, double timeoutSeconds = 3.0);

	EngineState State() const { return state_; }
	uint64_t FrameCount() const { return frameCount_; }
	void SaveSettings();

	// From the System_ functions in PSPHost.cpp.
	void QueueUIMessage(UIMessage message);

private:
	Engine() = default;
	~Engine();

	enum class FrameResult { Continue, End };

	// The core recognizes homebrew by where it is on the memory stick, so that's how it has to be booted.
	std::string ToMemoryStickPath(const std::string &path) const;
	void ThreadMain(std::string path);
	bool AttachSurface(const Surface &surface, std::string *error);
	void DetachSurface();
	FrameResult RunFrame();
	FrameResult UpdateBoot();
	FrameResult Emulate();
	void DrawToBackbuffer(bool showGame);
	bool StartBoot(const CoreParameter &param);
	void ShutdownGame();
	void ApplySize(int width, int height, float dpiScale);
	void ProcessUIMessages();
	void SetState(EngineState state);
	void End(ExitReason reason, const std::string &message);

	std::atomic<bool> initialized_{};
	EngineConfig config_;
	EngineCallbacks callbacks_;
	std::function<GraphicsContext *()> createGraphics_;

	std::thread thread_;
	std::atomic<EngineState> state_{EngineState::Idle};
	std::atomic<uint64_t> frameCount_{};

	// Everything down to the next blank line is guarded by mutex_, which is never held during a frame.
	std::mutex mutex_;
	std::condition_variable cond_;
	bool threadAlive_ = false;
	bool stopRequested_ = false;
	bool paused_ = false;
	bool pauseReached_ = false;
	Surface surface_;
	uint64_t surfaceGeneration_ = 0;
	uint64_t attachedGeneration_ = 0;
	bool resizePending_ = false;
	std::vector<UIMessage> uiMessages_;

	// Only touched by the emulation thread (or with no such thread).
	std::unique_ptr<GraphicsContext> graphics_;
	bool apiReady_ = false;
	bool attached_ = false;
	std::string gamePath_;
	ExitReason exitReason_ = ExitReason::Stopped;
	std::string exitMessage_;
};

}  // namespace pspkit
