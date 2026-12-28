// PPSSPPKit: embeds the PPSSPP core in another app. GPL 2.0 or later, like PPSSPP.
//
// The order of things here follows UI/NativeApp.cpp (NativeInit, NativeFrame) and UI/EmuScreen.cpp
// (boot, RunEmulation), minus everything that draws a UI.

#include "ppsspp_config.h"

#include <chrono>
#include <clocale>

#include "Common/CPUDetect.h"
#include "Common/Data/Text/I18n.h"
#include "Common/File/FileUtil.h"
#include "Common/File/Path.h"
#include "Common/File/VFS/DirectoryReader.h"
#include "Common/File/VFS/VFS.h"
#include "Common/GPU/ShaderTranslation.h"
#include "Common/GPU/thin3d.h"
#include "Common/Log.h"
#include "Common/Log/LogManager.h"
#include "Common/Net/HTTPRequest.h"
#include "Common/Net/Resolve.h"
#include "Common/System/Display.h"
#include "Common/System/OSD.h"
#include "Common/System/Request.h"
#include "Common/Thread/ThreadManager.h"
#include "Common/Thread/ThreadUtil.h"
#include "Common/TimeUtil.h"
#include "Core/Config.h"
#include "Core/ConfigValues.h"
#include "Core/Core.h"
#include "Core/CoreParameter.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/FileLoaders/DiskCachingFileLoader.h"
#include "Core/FrameTiming.h"
#include "Core/HLE/sceCtrl.h"
#include "Core/HLE/sceDisplay.h"
#include "Core/HW/Display.h"
#include "Core/MIPS/MIPS.h"
#include "Core/SaveState.h"
#include "Core/System.h"
#include "Core/Util/PortManager.h"
#include "Core/Util/RecentFiles.h"
#include "GPU/GPUCommon.h"

#include "PSPEngine.h"
#include "PSPHost.h"

namespace pspkit {

// The host decides how to lay out the view, so the game's picture is always centered and upright in it.
static const DisplayLayoutConfig &LayoutConfig() {
	return g_Config.GetDisplayLayoutConfig(DeviceOrientation::Landscape);
}

Engine &Engine::Get() {
	// Never destroyed: the core's globals would be gone before it.
	static Engine *engine = new Engine();
	return *engine;
}

Engine::~Engine() {}

bool Engine::Initialize(const EngineConfig &config, std::function<GraphicsContext *()> createGraphics, EngineCallbacks callbacks, std::string *error) {
	if (initialized_) {
		return true;
	}

	const Path assets(config.assetsDir);
	if (!File::Exists(assets / "compat.ini") || !File::Exists(assets / "flash0")) {
		*error = "PPSSPP's asset files are missing from " + config.assetsDir;
		return false;
	}
	const Path memoryStick(config.memoryStickDir);
	const Path dataDir(config.dataDir);
	const auto customCache = config.folders.find(Folder::Cache);
	const auto customGames = config.folders.find(Folder::Games);
	const Path cacheDir(customCache != config.folders.end() ? customCache->second : config.cacheDir);
	const Path gamesDir = customGames != config.folders.end() ? Path(customGames->second) : memoryStick / "ISO";
	for (const Path &dir : { memoryStick, dataDir, cacheDir, gamesDir }) {
		File::CreateFullPath(dir);
		if (!File::IsDirectory(dir)) {
			*error = "Couldn't create the folder " + dir.ToString();
			return false;
		}
	}

	g_Config.memStickDirectory = memoryStick;
	if (!SetUpFolders(config, error)) {
		return false;
	}

	TimeInit();
	net::Init();
	g_Config.Init();
	ShaderTranslationInit();
	g_threadManager.Init(cpu_info.num_cores, cpu_info.logical_cpu_count);
	g_recentFiles.EnsureThread();
	g_requestManager.Clear();
	g_VFS.Register("", new DirectoryReader(assets));

	g_Config.internalDataDirectory = dataDir;
	g_Config.defaultCurrentDirectory = memoryStick;
	g_Config.currentDirectory = gamesDir;
	if (!CreateSysDirectories()) {
		*error = "Couldn't create the PSP folders in " + config.memoryStickDir;
		return false;
	}
	g_Config.nandRootDirectory = GetSysDirectory(DIRECTORY_NAND);
	g_Config.appCacheDirectory = cacheDir;
	DiskCachingFileLoaderCache::SetCacheDir(cacheDir);
	g_DownloadManager.SetCacheDir(GetSysDirectory(DIRECTORY_APP_CACHE));

	g_logManager.Init(&g_Config.bEnableLogging);
	g_Config.SetSearchPath(GetSysDirectory(DIRECTORY_SYSTEM));
	g_Config.Load();
	// To Xcode's console, like PPSSPP's app. "Enable Logging" in ppsspp.ini turns it off.
	g_logManager.EnableOutput(LogOutput::Printf);
	g_logManager.SetFileLogPath(GetSysDirectory(DIRECTORY_DUMP) / "log.txt");

	// These need UI that isn't here.
	g_Config.bAchievementsEnable = false;
	g_Config.bCheckForNewVersion = false;
	g_Config.bAutoRun = true;
	g_Config.iInternalResolution = config.internalResolution;

	g_i18nrepo.LoadIni(g_Config.sLanguageIni);
	__UPnPInit(2000);

	config_ = config;
	createGraphics_ = std::move(createGraphics);
	callbacks_ = std::move(callbacks);
	initialized_ = true;
	return true;
}

// Control, from the host's threads.

bool Engine::Boot(const std::string &path, std::string *error) {
	if (!initialized_) {
		*error = "The emulator hasn't been initialized";
		return false;
	}
	if (!File::Exists(Path(path))) {
		*error = "No such file: " + path;
		return false;
	}
	Stop();
	{
		std::lock_guard<std::mutex> guard(mutex_);
		threadAlive_ = true;
		stopRequested_ = false;
		pauseReached_ = false;
		uiMessages_.clear();
		// Differs from surfaceGeneration_, so the thread starts by attaching.
		attachedGeneration_ = surfaceGeneration_ - 1;
	}
	exitReason_ = ExitReason::Stopped;
	exitMessage_.clear();
	frameCount_ = 0;
	SetState(EngineState::Booting);
	thread_ = std::thread([this, path] { ThreadMain(ToMemoryStickPath(path)); });
	return true;
}

void Engine::Stop() {
	{
		std::lock_guard<std::mutex> guard(mutex_);
		stopRequested_ = true;
		cond_.notify_all();
	}
	if (thread_.joinable()) {
		thread_.join();
	}
}

void Engine::SetSurface(const Surface &surface) {
	std::unique_lock<std::mutex> lock(mutex_);
	surface_ = surface;
	const uint64_t generation = ++surfaceGeneration_;
	resizePending_ = false;
	cond_.notify_all();
	cond_.wait(lock, [&] { return !threadAlive_ || attachedGeneration_ >= generation; });
}

void Engine::Resize(int pixelWidth, int pixelHeight, float dpiScale) {
	std::lock_guard<std::mutex> guard(mutex_);
	if (pixelWidth <= 0 || pixelHeight <= 0) {
		return;
	}
	surface_.pixelWidth = pixelWidth;
	surface_.pixelHeight = pixelHeight;
	surface_.dpiScale = dpiScale;
	resizePending_ = true;
}

bool Engine::SetPaused(bool paused, double timeoutSeconds) {
	std::unique_lock<std::mutex> lock(mutex_);
	paused_ = paused;
	cond_.notify_all();
	if (!paused) {
		return true;
	}
	return cond_.wait_for(lock, std::chrono::duration<double>(timeoutSeconds), [&] { return !threadAlive_ || pauseReached_ || !paused_; });
}

void Engine::SaveSettings() {
	if (initialized_) {
		g_Config.Save("PPSSPPKit");
	}
}

void Engine::QueueUIMessage(UIMessage message) {
	std::lock_guard<std::mutex> guard(mutex_);
	uiMessages_.push_back(message);
}

void Engine::SetState(EngineState state) {
	if (state_.exchange(state) != state && callbacks_.stateChanged) {
		callbacks_.stateChanged(state);
	}
}

// The emulation thread.

void Engine::End(ExitReason reason, const std::string &message) {
	exitReason_ = reason;
	exitMessage_ = message;
}

void Engine::ThreadMain(std::string path) {
	SetCurrentThreadName("EmuThread");
	gamePath_ = std::move(path);

	std::unique_lock<std::mutex> lock(mutex_);
	while (!stopRequested_) {
		if (attachedGeneration_ != surfaceGeneration_) {
			const Surface surface = surface_;
			const uint64_t generation = surfaceGeneration_;
			lock.unlock();
			std::string error;
			DetachSurface();
			const bool ok = !surface.Valid() || AttachSurface(surface, &error);
			lock.lock();
			attachedGeneration_ = generation;
			cond_.notify_all();
			if (!ok) {
				End(ExitReason::GraphicsFailed, error);
				break;
			}
			continue;
		}

		if (paused_ || !attached_) {
			pauseReached_ = true;
			cond_.notify_all();
			cond_.wait(lock, [&] { return stopRequested_ || attachedGeneration_ != surfaceGeneration_ || (!paused_ && attached_); });
			pauseReached_ = false;
			if (PSP_IsInited()) {
				// Don't try to catch up with the time spent paused.
				__DisplayRestartLagSyncClock();
			}
			continue;
		}

		const bool resize = resizePending_;
		const Surface surface = surface_;
		resizePending_ = false;
		lock.unlock();
		if (resize) {
			ApplySize(surface.pixelWidth, surface.pixelHeight, surface.dpiScale);
			graphics_->Resize();
			if (gpu) {
				gpu->NotifyDisplayResized();
			}
		}
		const FrameResult result = RunFrame();
		lock.lock();
		if (result == FrameResult::End) {
			break;
		}
	}
	lock.unlock();

	if (attached_) {
		// Within a frame, so the backend can free what the GPU holds on to. Also clears the view.
		graphics_->GetDrawContext()->BeginFrame(Draw::DebugFlags::NONE);
		ShutdownGame();
		DrawToBackbuffer(false);
		graphics_->GetDrawContext()->EndFrame();
		graphics_->GetDrawContext()->Present(Draw::PresentMode::FIFO);
	} else {
		ShutdownGame();
	}
	DetachSurface();
	if (apiReady_) {
		graphics_->ShutdownAPI();
		graphics_.reset();
		apiReady_ = false;
	}
	Core_SetGraphicsContext(nullptr);
	UpdateUIState(UISTATE_MENU);
	g_Config.Save("PPSSPPKit session end");

	SetState(EngineState::Idle);
	lock.lock();
	threadAlive_ = false;
	cond_.notify_all();
	lock.unlock();
	if (callbacks_.sessionEnded) {
		callbacks_.sessionEnded(exitReason_, exitMessage_);
	}
}

bool Engine::AttachSurface(const Surface &surface, std::string *error) {
	if (!apiReady_) {
		graphics_.reset(createGraphics_());
		if (!graphics_ || !graphics_->InitAPI(nullptr, &g_Config.sVulkanDevice, error)) {
			graphics_.reset();
			return false;
		}
		apiReady_ = true;
	}
	ApplySize(surface.pixelWidth, surface.pixelHeight, surface.dpiScale);
	if (!graphics_->InitSurface(surface.system, surface.data1, surface.data2, error)) {
		return false;
	}
	graphics_->ThreadStart();
	Core_SetGraphicsContext(graphics_.get());
	attached_ = true;
	if (gpu) {
		gpu->DeviceRestore(graphics_->GetDrawContext());
		gpu->NotifyDisplayResized();
	}
	return true;
}

void Engine::DetachSurface() {
	if (!attached_) {
		return;
	}
	graphics_->NotifyEmuThreadExit();
	if (gpu) {
		gpu->DeviceLost();
	}
	graphics_->ThreadEnd();
	graphics_->ShutdownSurface();
	attached_ = false;
}

void Engine::ApplySize(int width, int height, float dpiScale) {
	g_display.Recalculate(width, height, dpiScale, dpiScale, 1.0f);
	PSP_CoreParameter().pixelWidth = g_display.pixel_xres;
	PSP_CoreParameter().pixelHeight = g_display.pixel_yres;
}

void Engine::ProcessUIMessages() {
	std::vector<UIMessage> messages;
	{
		std::lock_guard<std::mutex> guard(mutex_);
		messages.swap(uiMessages_);
	}
	if (!gpu) {
		return;
	}
	for (UIMessage message : messages) {
		switch (message) {
		case UIMessage::GPU_CONFIG_CHANGED:
			gpu->NotifyConfigChanged();
			break;
		case UIMessage::GPU_RENDER_RESIZED:
			gpu->NotifyRenderResized(LayoutConfig());
			break;
		case UIMessage::GPU_DISPLAY_RESIZED:
			gpu->NotifyDisplayResized();
			break;
		default:
			break;
		}
	}
}

bool Engine::StartBoot(const CoreParameter &param) {
	currentMIPS = &mipsr4k;
	return PSP_InitStart(param);
}

void Engine::ShutdownGame() {
	if (PSP_GetBootState() != BootState::Off) {
		PSP_Shutdown(true);
	}
}

Engine::FrameResult Engine::UpdateBoot() {
	switch (PSP_GetBootState()) {
	case BootState::Complete:
	{
		if (coreState != CORE_POWERDOWN) {
			return FrameResult::Continue;
		}
		// Either the game quit, or it asked for something else to be run in its place.
		BootRequest request;
		if (!PSP_TakeBootRequest(&request)) {
			End(ExitReason::GameExited, "");
			return FrameResult::End;
		}
		ShutdownGame();
		CoreParameter param = PSP_CoreParameter();
		request.ApplyTo(&param);
		if (!StartBoot(param)) {
			End(ExitReason::BootFailed, "Couldn't restart the emulator");
			return FrameResult::End;
		}
		SetState(EngineState::Booting);
		return FrameResult::Continue;
	}

	case BootState::Off:
	{
		CoreParameter param{};
		param.cpuCore = (CPUCore)g_Config.iCpuCore;
		param.bUseVertexDecoderJit = System_GetPropertyBool(SYSPROP_CAN_JIT);
		param.gpuCore = GetGPUBackend() == GPUBackend::METAL ? GPUCORE_METAL : GPUCORE_VULKAN;
		param.graphicsContext = graphics_.get();
		param.enableSound = g_Config.bEnableSound;
		param.fileToStart = Path(gamePath_);
		param.updateRecent = false;
		param.pixelWidth = g_display.pixel_xres;
		param.pixelHeight = g_display.pixel_yres;
		if (g_Config.iInternalResolution <= 0) {
			param.renderWidth = param.pixelWidth;
			param.renderHeight = param.pixelHeight;
		} else {
			param.renderWidth = 480 * g_Config.iInternalResolution;
			param.renderHeight = 272 * g_Config.iInternalResolution;
		}
		if (!StartBoot(param)) {
			End(ExitReason::BootFailed, "Couldn't start the emulator");
			return FrameResult::End;
		}
		return FrameResult::Continue;
	}

	default:
		break;
	}

	std::string error;
	switch (PSP_InitUpdate(&error)) {
	case BootState::Complete:
		coreState = CORE_RUNNING_CPU;
		UpdateUIState(UISTATE_INGAME);
		if (g_paramSFO.IsValid()) {
			SaveState::Rescan(SaveState::GetGamePrefix(g_paramSFO));
		}
		SetState(EngineState::Running);
		break;
	case BootState::Failed:
		End(ExitReason::BootFailed, error.empty() ? "The game couldn't be loaded" : error);
		return FrameResult::End;
	default:
		break;
	}
	return FrameResult::Continue;
}

Engine::FrameResult Engine::Emulate() {
	const DisplayLayoutConfig &layout = LayoutConfig();
	__DisplaySetDisplayLayoutConfig(layout);
	// Without buffered rendering, the game would draw straight to a backbuffer that isn't bound yet.
	g_Config.bSkipBufferEffects = false;

	PSP_UpdateDebugStats(false);
	SaveState::Process();
	gpu->BeginHostFrame(layout);
	PSP_RunLoopWhileState();

	FrameResult result = FrameResult::Continue;
	switch (coreState) {
	case CORE_NEXTFRAME:
		coreState = CORE_RUNNING_CPU;
		frameCount_++;
		break;
	case CORE_STEPPING_CPU:
	case CORE_STEPPING_GE:
	case CORE_RUNTIME_ERROR:
	{
		const MIPSExceptionInfo &info = Core_GetExceptionInfo();
		if (info.type != MIPSExceptionType::NONE) {
			End(ExitReason::Crashed, std::string(ExceptionTypeAsString(info.type)) + ": " + info.info);
			result = FrameResult::End;
		} else {
			// A debugger stop, and there's no debugger.
			Core_Resume();
		}
		break;
	}
	default:
		break;
	}

	gpu->PrepareCopyDisplayToOutput(layout);
	gpu->EndHostFrame();
	return result;
}

void Engine::DrawToBackbuffer(bool showGame) {
	using namespace Draw;
	DrawContext *draw = graphics_->GetDrawContext();
	draw->BindFramebufferAsRenderTarget(draw->GetPrimarySwapchain(), { RPAction::CLEAR, RPAction::CLEAR, RPAction::CLEAR, 0xFF000000 }, "BackBuffer");
	const Viewport viewport{ 0.0f, 0.0f, (float)g_display.pixel_xres, (float)g_display.pixel_yres, 0.0f, 1.0f };
	draw->SetViewport(viewport);
	draw->SetScissorRect(0, 0, g_display.pixel_xres, g_display.pixel_yres);
	draw->SetTargetSize(g_display.pixel_xres, g_display.pixel_yres);
	if (showGame) {
		gpu->CopyDisplayToOutput(LayoutConfig());
	}
}

Engine::FrameResult Engine::RunFrame() {
	const double startTime = time_now_d();
	Core_StateProcessed();
	g_requestManager.ProcessRequests();
	g_DownloadManager.Update();
	g_OSD.Update();
	ProcessUIMessages();

	Draw::DrawContext *draw = graphics_->GetDrawContext();
	draw->BeginFrame(Draw::DebugFlags::NONE);
	FrameResult result;
	bool inGame;
	{
		std::lock_guard<std::mutex> emuStateGuard(g_frameMutex);
		g_frameTiming.ComputePresentMode(draw, false);
		result = UpdateBoot();
		inGame = result == FrameResult::Continue && PSP_IsInited() && gpu;
		if (inGame) {
			result = Emulate();
		} else {
			Core_ProcessCPUQueue();
		}
		DrawToBackbuffer(inGame);
	}
	draw->EndFrame();
	g_frameTiming.PostSubmit();
	draw->Present(g_frameTiming.PresentMode());
	graphics_->Poll();

	if (!inGame) {
		// The emulated display paces the game. Nothing paces this.
		const double left = 1.0 / 60.0 - (time_now_d() - startTime);
		if (left > 0.0) {
			sleep_precise(left, "boot");
		}
	}
	return result;
}

}  // namespace pspkit
