// PPSSPPKit: embeds the PPSSPP core in another app. GPL 2.0 or later, like PPSSPP.

#import "PSPEmulator.h"

#import <AVFoundation/AVFoundation.h>
#import <QuartzCore/CAMetalLayer.h>
#import <UIKit/UIKit.h>

#include <algorithm>
#include <memory>
#include <string>

#include "Common/GPU/Metal/MetalGraphicsContext.h"
#include "Core/HLE/sceCtrl.h"
#include "ios/iOSCoreAudio.h"

#include "PSPEngine.h"
#include "PSPHost.h"

NSErrorDomain const PSPEmulatorErrorDomain = @"PSPEmulatorErrorDomain";

// Core/Util/DarwinFileSystemServices.mm presents a folder picker from this, in PPSSPP's own app.
UIViewController *sharedViewController = nil;

static NSString *ToNSString(const std::string &string) {
	return [[NSString alloc] initWithBytes:string.data() length:string.size() encoding:NSUTF8StringEncoding] ?: @"";
}

static std::string ToPath(NSURL *URL) {
	return std::string(URL.fileSystemRepresentation ?: "");
}

static NSError *MakeError(PSPEmulatorError code, const std::string &message) {
	return [NSError errorWithDomain:PSPEmulatorErrorDomain code:code userInfo:@{ NSLocalizedDescriptionKey: ToNSString(message) }];
}

static pspkit::Folder ToFolder(PSPFolder folder) {
	switch (folder) {
	case PSPFolderGames: return pspkit::Folder::Games;
	case PSPFolderHomebrew: return pspkit::Folder::Homebrew;
	case PSPFolderSaves: return pspkit::Folder::Saves;
	case PSPFolderSaveStates: return pspkit::Folder::SaveStates;
	case PSPFolderSettings: return pspkit::Folder::Settings;
	case PSPFolderCheats: return pspkit::Folder::Cheats;
	case PSPFolderTextures: return pspkit::Folder::Textures;
	case PSPFolderPlugins: return pspkit::Folder::Plugins;
	case PSPFolderShaders: return pspkit::Folder::Shaders;
	case PSPFolderOverlays: return pspkit::Folder::Overlays;
	case PSPFolderSystemFiles: return pspkit::Folder::SystemFiles;
	case PSPFolderCache: return pspkit::Folder::Cache;
	}
}

@interface PSPConfiguration ()

// By PSPFolder.
@property (nonatomic, copy) NSDictionary<NSNumber *, NSURL *> *folderURLs;

@end

@implementation PSPConfiguration

- (instancetype)init {
	if (self = [super init]) {
		NSURL *documents = [NSFileManager.defaultManager URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
		_memoryStickURL = [documents URLByAppendingPathComponent:@"PPSSPP" isDirectory:YES];
		_folderURLs = @{};
		_additionalGameFolderURLs = @[];
		_internalResolution = 2;
	}
	return self;
}

- (id)copyWithZone:(NSZone *)zone {
	PSPConfiguration *copy = [[PSPConfiguration allocWithZone:zone] init];
	copy.memoryStickURL = self.memoryStickURL;
	copy.folderURLs = self.folderURLs;
	copy.additionalGameFolderURLs = self.additionalGameFolderURLs;
	copy.internalResolution = self.internalResolution;
	copy.allowsJIT = self.allowsJIT;
	return copy;
}

- (void)setURL:(NSURL *)URL forFolder:(PSPFolder)folder {
	NSMutableDictionary<NSNumber *, NSURL *> *URLs = [self.folderURLs mutableCopy];
	URLs[@(folder)] = [URL copy];
	self.folderURLs = URLs;
}

- (NSURL *)URLForFolder:(PSPFolder)folder {
	return self.folderURLs[@(folder)];
}

@end

@interface PSPGame ()

- (instancetype)initWithEntry:(const pspkit::GameEntry &)entry;

@end

@implementation PSPGame

- (instancetype)initWithEntry:(const pspkit::GameEntry &)entry {
	if (self = [super init]) {
		_URL = [NSURL fileURLWithPath:ToNSString(entry.path)];
		_title = ToNSString(entry.title);
		_gameID = ToNSString(entry.gameID);
		_version = ToNSString(entry.version);
		_region = ToNSString(entry.region);
		if (!entry.iconPNG.empty()) {
			_iconData = [NSData dataWithBytes:entry.iconPNG.data() length:entry.iconPNG.size()];
		}
		_sizeInBytes = entry.sizeInBytes;
		_homebrew = entry.isHomebrew;
	}
	return self;
}

@end

static void *LayerSizeContext = &LayerSizeContext;

@interface PSPEmulator ()

- (instancetype)initPrivate;
- (void)engineStateChanged:(PSPEmulatorState)state;
- (void)sessionEndedWithReason:(pspkit::ExitReason)reason message:(NSString *)message;

@end

@implementation PSPEmulator {
	// Booting and stopping wait for the emulation thread, so they're kept off the main thread, and in order.
	dispatch_queue_t _controlQueue;
	// What's below belongs to the main thread.
	CALayer *_observedLayer;
	BOOL _surfaceAttached;
	CGSize _pixelSize;
	BOOL _inactive;
	BOOL _audioRunning;
	NSInteger _pendingBoots;
}

+ (PSPEmulator *)sharedEmulator {
	static PSPEmulator *emulator;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		emulator = [[PSPEmulator alloc] initPrivate];
	});
	return emulator;
}

- (instancetype)initPrivate {
	if (self = [super init]) {
		_controlQueue = dispatch_queue_create("org.ppsspp.ppssppkit.control", DISPATCH_QUEUE_SERIAL);
	}
	return self;
}

#pragma mark - Setup

- (BOOL)setUpWithConfiguration:(PSPConfiguration *)configuration error:(NSError **)error {
	NSAssert(NSThread.isMainThread, @"Use PSPEmulator from the main thread");
	if (pspkit::Engine::Get().IsInitialized()) {
		return YES;
	}

	NSArray<NSURL *> *folderURLs = [@[configuration.memoryStickURL] arrayByAddingObjectsFromArray:configuration.folderURLs.allValues];
	for (NSURL *URL in folderURLs) {
		if (!URL.isFileURL) {
			if (error) {
				*error = MakeError(PSPEmulatorErrorSetup, "Not the URL of a folder: " + std::string(URL.absoluteString.UTF8String ?: ""));
			}
			return NO;
		}
	}

	NSFileManager *files = NSFileManager.defaultManager;
	NSURL *documents = [files URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
	NSURL *support = [files URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask].firstObject;
	NSURL *caches = [files URLsForDirectory:NSCachesDirectory inDomains:NSUserDomainMask].firstObject;
	NSURL *resources = [NSBundle bundleForClass:PSPEmulator.class].resourceURL;

	pspkit::HostHooks &hooks = pspkit::Hooks();
	hooks.systemName = "iOS " + std::string(UIDevice.currentDevice.systemVersion.UTF8String);
	NSString *language = [NSLocale.preferredLanguages.firstObject stringByReplacingOccurrencesOfString:@"-" withString:@"_"];
	if (language.length) {
		hooks.languageRegion = language.UTF8String;
	}
	hooks.documentsDir = ToPath(documents);
	hooks.tempDir = NSTemporaryDirectory().fileSystemRepresentation;
	hooks.canJIT = configuration.allowsJIT;
	hooks.runOnMainThread = [](std::function<void()> function) {
		dispatch_async(dispatch_get_main_queue(), ^{
			function();
		});
	};

	pspkit::EngineConfig config;
	config.assetsDir = ToPath([resources URLByAppendingPathComponent:@"assets" isDirectory:YES]);
	config.memoryStickDir = ToPath(configuration.memoryStickURL);
	config.dataDir = ToPath([support URLByAppendingPathComponent:@"PPSSPPKit" isDirectory:YES]);
	config.cacheDir = ToPath([caches URLByAppendingPathComponent:@"PPSSPPKit" isDirectory:YES]);
	for (NSNumber *folder in configuration.folderURLs) {
		config.folders[ToFolder((PSPFolder)folder.integerValue)] = ToPath(configuration.folderURLs[folder]);
	}
	for (NSURL *URL in configuration.additionalGameFolderURLs) {
		config.extraGameDirs.push_back(ToPath(URL));
	}
	config.internalResolution = (int)std::clamp<NSInteger>(configuration.internalResolution, 0, 10);

	// The emulator is never deallocated, but the engine shouldn't be what decides that.
	__weak PSPEmulator *weakSelf = self;
	pspkit::EngineCallbacks callbacks;
	callbacks.stateChanged = [weakSelf](pspkit::EngineState state) {
		PSPEmulatorState newState = PSPEmulatorStateIdle;
		if (state == pspkit::EngineState::Booting) {
			newState = PSPEmulatorStateBooting;
		} else if (state == pspkit::EngineState::Running) {
			newState = PSPEmulatorStateRunning;
		}
		dispatch_async(dispatch_get_main_queue(), ^{
			[weakSelf engineStateChanged:newState];
		});
	};
	callbacks.sessionEnded = [weakSelf](pspkit::ExitReason reason, const std::string &message) {
		NSString *text = ToNSString(message);
		dispatch_async(dispatch_get_main_queue(), ^{
			[weakSelf sessionEndedWithReason:reason message:text];
		});
	};

	std::string message;
	if (!pspkit::Engine::Get().Initialize(config, [] { return new MetalGraphicsContext(); }, callbacks, &message)) {
		if (error) {
			*error = MakeError(PSPEmulatorErrorSetup, message);
		}
		return NO;
	}

	NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
	[center addObserver:self selector:@selector(willResignActive:) name:UIApplicationWillResignActiveNotification object:nil];
	[center addObserver:self selector:@selector(didBecomeActive:) name:UIApplicationDidBecomeActiveNotification object:nil];
	[center addObserver:self selector:@selector(audioInterrupted:) name:AVAudioSessionInterruptionNotification object:nil];

	// The view may have been set already.
	[self updateSurface];
	return YES;
}

- (NSURL *)URLForFolder:(PSPFolder)folder {
	const std::string path = pspkit::Engine::Get().FolderPath(ToFolder(folder));
	return path.empty() ? nil : [NSURL fileURLWithPath:ToNSString(path) isDirectory:YES];
}

#pragma mark - Games

- (void)loadInstalledGamesWithCompletion:(void (^)(NSArray<PSPGame *> *))completion {
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		NSMutableArray<PSPGame *> *games = [NSMutableArray array];
		for (const pspkit::GameEntry &entry : pspkit::Engine::Get().ListGames()) {
			[games addObject:[[PSPGame alloc] initWithEntry:entry]];
		}
		dispatch_async(dispatch_get_main_queue(), ^{
			completion(games);
		});
	});
}

- (void)bootGame:(PSPGame *)game {
	[self bootGameAtURL:game.URL];
}

- (void)bootGameAtURL:(NSURL *)URL {
	NSAssert(NSThread.isMainThread, @"Use PSPEmulator from the main thread");
	const std::string path = ToPath(URL);
	_paused = NO;
	[self updatePause];
	_pendingBoots++;
	dispatch_async(_controlQueue, ^{
		std::string message;
		const bool ok = pspkit::Engine::Get().Boot(path, &message);
		dispatch_async(dispatch_get_main_queue(), ^{
			self->_pendingBoots--;
			if (!ok) {
				const BOOL setUp = pspkit::Engine::Get().IsInitialized();
				[self gameEndedWithError:MakeError(setUp ? PSPEmulatorErrorBoot : PSPEmulatorErrorNotSetUp, message)];
			}
		});
	});
}

- (void)stopWithCompletion:(void (^)(void))completion {
	dispatch_async(_controlQueue, ^{
		pspkit::Engine::Get().Stop();
		if (completion) {
			dispatch_async(dispatch_get_main_queue(), completion);
		}
	});
}

- (void)engineStateChanged:(PSPEmulatorState)state {
	_state = state;
	[self updateAudio];
	if ([self.delegate respondsToSelector:@selector(emulator:didChangeState:)]) {
		[self.delegate emulator:self didChangeState:state];
	}
}

- (void)sessionEndedWithReason:(pspkit::ExitReason)reason message:(NSString *)message {
	const std::string text = message.UTF8String;
	switch (reason) {
	case pspkit::ExitReason::Stopped:
		break;
	case pspkit::ExitReason::GameExited:
		[self gameEndedWithError:nil];
		break;
	case pspkit::ExitReason::BootFailed:
		[self gameEndedWithError:MakeError(PSPEmulatorErrorBoot, text)];
		break;
	case pspkit::ExitReason::GraphicsFailed:
		[self gameEndedWithError:MakeError(PSPEmulatorErrorGraphics, text)];
		break;
	case pspkit::ExitReason::Crashed:
		[self gameEndedWithError:MakeError(PSPEmulatorErrorCrash, text)];
		break;
	}
}

- (void)gameEndedWithError:(NSError *)error {
	// Another game is on its way already, so this is old news.
	if (_pendingBoots > 0) {
		return;
	}
	if ([self.delegate respondsToSelector:@selector(emulator:gameDidEndWithError:)]) {
		[self.delegate emulator:self gameDidEndWithError:error];
	}
}

#pragma mark - Pausing

- (void)pause {
	_paused = YES;
	[self updatePause];
}

- (void)resume {
	_paused = NO;
	[self updatePause];
}

- (void)updatePause {
	const bool paused = _paused || _inactive;
	// Waits for the current frame. In the background, iOS doesn't allow any GPU work.
	pspkit::Engine::Get().SetPaused(paused);
	[self updateAudio];
}

- (void)updateAudio {
	const BOOL wanted = _state == PSPEmulatorStateRunning && !_paused && !_inactive;
	if (wanted == _audioRunning) {
		return;
	}
	_audioRunning = wanted;
	if (wanted) {
		iOSCoreAudioInit();
	} else {
		iOSCoreAudioShutdown();
	}
}

- (void)willResignActive:(NSNotification *)notification {
	_inactive = YES;
	[self updatePause];
	// The app might not get another chance.
	pspkit::Engine::Get().SaveSettings();
}

- (void)didBecomeActive:(NSNotification *)notification {
	_inactive = NO;
	[self updatePause];
}

- (void)audioInterrupted:(NSNotification *)notification {
	if ([notification.userInfo[AVAudioSessionInterruptionTypeKey] unsignedIntegerValue] != AVAudioSessionInterruptionTypeEnded) {
		return;
	}
	// iOS stopped the audio. The game went on, or is paused with the app.
	dispatch_async(dispatch_get_main_queue(), ^{
		if (self->_audioRunning) {
			iOSCoreAudioShutdown();
			iOSCoreAudioInit();
		}
	});
}

#pragma mark - Rendering

- (void)setRenderView:(MTKView *)view {
	NSAssert(NSThread.isMainThread, @"Use PSPEmulator from the main thread");
	if (view == _renderView) {
		return;
	}
	if (_observedLayer) {
		[_observedLayer removeObserver:self forKeyPath:@"bounds" context:LayerSizeContext];
		[_observedLayer removeObserver:self forKeyPath:@"contentsScale" context:LayerSizeContext];
	}
	if (_surfaceAttached) {
		// Returns once the emulation thread has let go of the old layer. Don't release the view before that.
		pspkit::Engine::Get().SetSurface(pspkit::Surface());
		_surfaceAttached = NO;
	}
	_renderView = view;
	_observedLayer = view.layer;
	if (!view) {
		return;
	}

	if (!view.device) {
		view.device = MTLCreateSystemDefaultDevice();
	}
	view.colorPixelFormat = MTLPixelFormatBGRA8Unorm;
	view.depthStencilPixelFormat = MTLPixelFormatInvalid;
	view.sampleCount = 1;
	view.framebufferOnly = NO;
	view.paused = YES;
	view.enableSetNeedsDisplay = NO;
	view.autoResizeDrawable = NO;
	view.opaque = YES;

	[_observedLayer addObserver:self forKeyPath:@"bounds" options:0 context:LayerSizeContext];
	[_observedLayer addObserver:self forKeyPath:@"contentsScale" options:0 context:LayerSizeContext];
	[self updateSurface];
}

- (void)observeValueForKeyPath:(NSString *)keyPath ofObject:(id)object change:(NSDictionary *)change context:(void *)context {
	if (context == LayerSizeContext) {
		[self updateSurface];
	} else {
		[super observeValueForKeyPath:keyPath ofObject:object change:change context:context];
	}
}

- (void)renderViewSizeDidChange {
	[self updateSurface];
}

- (void)updateSurface {
	if (!_renderView || !pspkit::Engine::Get().IsInitialized()) {
		return;
	}
	CALayer *layer = _renderView.layer;
	const CGFloat scale = layer.contentsScale;
	// Computed the way MetalGraphicsContext does.
	const CGSize size = CGSizeMake((int)(layer.bounds.size.width * scale), (int)(layer.bounds.size.height * scale));
	if (size.width < 1 || size.height < 1 || (_surfaceAttached && CGSizeEqualToSize(size, _pixelSize))) {
		return;
	}
	_pixelSize = size;

	// The same as PPSSPP's app: 240 units to the inch.
	const BOOL isPad = UIDevice.currentDevice.userInterfaceIdiom == UIUserInterfaceIdiomPad;
	const float dpiScale = 240.0f / ((isPad ? 200.0f : 150.0f) * (float)scale);
	if (_surfaceAttached) {
		pspkit::Engine::Get().Resize((int)size.width, (int)size.height, dpiScale);
		return;
	}

	pspkit::Surface surface;
	surface.system = WINDOWSYSTEM_METAL_EXT;
	surface.data1 = (__bridge void *)layer;
	surface.pixelWidth = (int)size.width;
	surface.pixelHeight = (int)size.height;
	surface.dpiScale = dpiScale;
	_surfaceAttached = YES;
	pspkit::Engine::Get().SetSurface(surface);
}

#pragma mark - Input

- (void)setButtons:(PSPButtons)buttons pressed:(BOOL)pressed {
	__CtrlUpdateButtons(pressed ? buttons : 0, pressed ? 0 : buttons);
}

- (void)setAnalogStickX:(float)x y:(float)y {
	__CtrlSetAnalogXY(CTRL_STICK_LEFT, std::clamp(x, -1.0f, 1.0f), std::clamp(y, -1.0f, 1.0f));
}

@end
