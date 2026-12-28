// PPSSPPKit: embeds the PPSSPP core in another app. GPL 2.0 or later, like PPSSPP.

#import <Foundation/Foundation.h>
#import <MetalKit/MetalKit.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSErrorDomain const PSPEmulatorErrorDomain;

typedef NS_ERROR_ENUM(PSPEmulatorErrorDomain, PSPEmulatorError) {
	/// The folders couldn't be created, or PPSSPP's own files are missing from the framework.
	PSPEmulatorErrorSetup = 1,
	/// A call that needs setUpWithConfiguration:error: to have succeeded first.
	PSPEmulatorErrorNotSetUp = 2,
	/// The game file is missing, damaged, or not a PSP game.
	PSPEmulatorErrorBoot = 3,
	/// Metal isn't available, or couldn't use the view.
	PSPEmulatorErrorGraphics = 4,
	/// The game did something the PSP or the emulator couldn't handle.
	PSPEmulatorErrorCrash = 5,
};

typedef NS_ENUM(NSInteger, PSPEmulatorState) {
	PSPEmulatorStateIdle,
	PSPEmulatorStateBooting,
	PSPEmulatorStateRunning,
};

/// The PSP's buttons. The values are the PSP's own.
typedef NS_OPTIONS(uint32_t, PSPButtons) {
	PSPButtonSelect = 0x0001,
	PSPButtonStart = 0x0008,
	PSPButtonUp = 0x0010,
	PSPButtonRight = 0x0020,
	PSPButtonDown = 0x0040,
	PSPButtonLeft = 0x0080,
	PSPButtonL = 0x0100,
	PSPButtonR = 0x0200,
	PSPButtonTriangle = 0x1000,
	PSPButtonCircle = 0x2000,
	PSPButtonCross = 0x4000,
	PSPButtonSquare = 0x8000,
	PSPButtonHome = 0x00010000,
};

/// The folders the emulator uses. Each has a usual place in PSPConfiguration's memoryStickURL.
typedef NS_ENUM(NSInteger, PSPFolder) {
	/// Disc images: ISO, CSO, CHD and PBP files. Usually ISO, though games are found anywhere in the root folder.
	/// If you set this, they're only looked for in here, in PSPFolderHomebrew, and in additionalGameFolderURLs.
	PSPFolderGames,
	/// Homebrew, with a folder for each program, and downloadable content for games. Usually PSP/GAME.
	PSPFolderHomebrew,
	/// What games save. Usually PSP/SAVEDATA.
	PSPFolderSaves,
	/// Usually PSP/PPSSPP_STATE.
	PSPFolderSaveStates,
	/// ppsspp.ini, the settings of single games, and logs. Usually PSP/SYSTEM.
	PSPFolderSettings,
	/// Usually PSP/Cheats.
	PSPFolderCheats,
	/// Replacement textures, with a folder for each game. Usually PSP/TEXTURES.
	PSPFolderTextures,
	/// Usually PSP/PLUGINS.
	PSPFolderPlugins,
	/// Extra post-processing shaders. Usually PSP/SHADERS.
	PSPFolderShaders,
	/// Pictures around the game's. Usually PSP/OVERLAYS.
	PSPFolderOverlays,
	/// Files from a PSP's own flash memory, such as its fonts. Not required. Usually PSP/NAND.
	PSPFolderSystemFiles,
	/// Compiled shaders and the like, which can be deleted while no game runs. Usually not on the memory stick,
	/// but in Library/Caches/PPSSPPKit.
	PSPFolderCache,
};

/// Everything here has a usable default.
@interface PSPConfiguration : NSObject <NSCopying>

/// The root folder: the PSP's memory stick. Everything goes in here that doesn't have a folder of its own, set
/// with setURL:forFolder:. Default: Documents/PPSSPP.
@property (nonatomic, copy) NSURL *memoryStickURL;

/// Puts one of the folders somewhere else, in the root folder or outside it. It's created if needed. Nil puts it
/// back in its usual place.
///
/// Files that are in the usual place move to the new one during setup, except for games and the cache. If the new one already has something by the
/// same name, that's kept, and the other one stays behind in a folder with "-old" after its name. Nothing moves when
/// a folder is changed from one place of your own to another, or put back.
///
/// If a folder is outside the app's container, call startAccessingSecurityScopedResource on the URL before setup,
/// and don't stop accessing it.
- (void)setURL:(nullable NSURL *)URL forFolder:(PSPFolder)folder NS_SWIFT_NAME(setURL(_:for:));
/// Nil if the folder is in its usual place.
- (nullable NSURL *)URLForFolder:(PSPFolder)folder NS_SWIFT_NAME(url(for:));

/// More folders to look for games in, such as Documents itself. Default: none.
@property (nonatomic, copy) NSArray<NSURL *> *additionalGameFolderURLs;

/// The resolution games are rendered at, as a multiple of the PSP's 480x272. 0 matches the view.
/// Default: 2.
@property (nonatomic) NSInteger internalResolution;

/// Whether to translate PSP code to native code, which is much faster. iOS only lets an app do that while a
/// debugger is attached or was, and kills it otherwise, so only set this if you know that to be the case.
/// Default: NO, which interprets the code instead.
@property (nonatomic) BOOL allowsJIT;

@end

/// A game found on the device.
@interface PSPGame : NSObject

@property (nonatomic, readonly, copy) NSURL *URL;
@property (nonatomic, readonly, copy) NSString *title;
/// Like ULUS10064. Made up from the name for homebrew, which has none.
@property (nonatomic, readonly, copy) NSString *gameID;
@property (nonatomic, readonly, copy) NSString *version;
@property (nonatomic, readonly, copy) NSString *region;
/// A PNG, normally 144x80. Nil if the game has none.
@property (nonatomic, readonly, copy, nullable) NSData *iconData;
@property (nonatomic, readonly) uint64_t sizeInBytes;
@property (nonatomic, readonly, getter=isHomebrew) BOOL homebrew;

- (instancetype)init NS_UNAVAILABLE;
+ (instancetype)new NS_UNAVAILABLE;

@end

@class PSPEmulator;

/// All of these are called on the main thread.
@protocol PSPEmulatorDelegate <NSObject>
@optional

- (void)emulator:(PSPEmulator *)emulator didChangeState:(PSPEmulatorState)state;

/// The game ended by itself. The error is nil if it quit normally. Not called after -stopWithCompletion:,
/// or when another game is booted in its place.
- (void)emulator:(PSPEmulator *)emulator gameDidEndWithError:(nullable NSError *)error;

@end

/// The PSP. There can only be one, because the emulator keeps its state in globals.
/// Use it from the main thread, unless noted otherwise.
@interface PSPEmulator : NSObject

@property (class, nonatomic, readonly) PSPEmulator *sharedEmulator NS_SWIFT_NAME(shared);

@property (nonatomic, weak, nullable) id<PSPEmulatorDelegate> delegate;
@property (nonatomic, readonly) PSPEmulatorState state;
@property (nonatomic, readonly, getter=isPaused) BOOL paused;

/// Creates the folders the emulator needs and loads its settings. Call this first. Only the first successful
/// call in the life of the app does anything.
- (BOOL)setUpWithConfiguration:(PSPConfiguration *)configuration error:(NSError **)error NS_SWIFT_NAME(setUp(with:));

/// Where a folder is, whether it's in its usual place or not. Nil before setup.
- (nullable NSURL *)URLForFolder:(PSPFolder)folder NS_SWIFT_NAME(url(for:));

/// Looks for games and reads their titles and icons in the background. Sorted by title. Works while a game is
/// running, too. The completion handler is called on the main thread.
- (void)loadInstalledGamesWithCompletion:(void (^)(NSArray<PSPGame *> *games))completion;

/// The view the game is drawn in, which can be changed or taken away at any time. A game without one waits.
///
/// The emulator draws to the view's layer from a thread of its own. It turns the view's own drawing off, so leave
/// its delegate, paused and drawableSize alone. The picture keeps its shape, with black bars around it.
@property (nonatomic, strong, nullable) MTKView *renderView;

/// Starts a game, in place of the one that's running, if any. Returns right away. Failures are reported to the
/// delegate. Starting waits until there's a renderView with a size.
- (void)bootGame:(PSPGame *)game NS_SWIFT_NAME(boot(_:));

/// The same, for a game that isn't on the list: an ISO, CSO, CHD or PBP file, or a homebrew folder.
/// If it's outside the app's container, call startAccessingSecurityScopedResource on the URL first.
- (void)bootGameAtURL:(NSURL *)URL NS_SWIFT_NAME(boot(at:));

/// The emulator also pauses by itself while the app is inactive. That doesn't change isPaused.
- (void)pause;
- (void)resume;

/// Ends the game. The completion handler is called on the main thread, once it's gone.
- (void)stopWithCompletion:(nullable void (^)(void))completion NS_SWIFT_NAME(stop(completion:));

/// Any thread.
- (void)setButtons:(PSPButtons)buttons pressed:(BOOL)pressed NS_SWIFT_NAME(setButtons(_:pressed:));

/// The analog nub, from -1 to 1. Positive is right and up. Any thread.
- (void)setAnalogStickX:(float)x y:(float)y NS_SWIFT_NAME(setAnalogStick(x:y:));

/// Call this if the picture doesn't follow a change of the view's size. Normally it does.
- (void)renderViewSizeDidChange;

- (instancetype)init NS_UNAVAILABLE;
+ (instancetype)new NS_UNAVAILABLE;

@end

NS_ASSUME_NONNULL_END
