# PPSSPPKit

The PPSSPP emulator core as an iOS framework with no UI, for embedding in another app's Xcode project. `CMakeLists.txt` generates `PPSSPPKit.xcodeproj`. The bridge in `Sources/` creates the folders, lists the installed games, boots one and draws it in an `MTKView` you provide.

It was written for PPSSPP commit `29f0a23d470b` and needs a Mac with Xcode, CMake 3.20 or later, and Git. It runs on iOS 15 and later, on arm64.

## Generate the project

1. Put this folder in the root of the PPSSPP source, next to its `Core` and `GPU` folders.
2. In Terminal, in the PPSSPP source folder:

   ```sh
   sh PPSSPPKit/generate.sh
   ```

The script downloads the libraries that GitHub's zip downloads of PPSSPP leave out, then runs CMake.

## Add it to your app

1. Drag `PPSSPPKit/build/PPSSPPKit.xcodeproj` from Finder into your app's project in Xcode.
2. In your app target's General tab, under Frameworks, Libraries, and Embedded Content, press + and add `PPSSPPKit.framework`. Leave it on Embed & Sign.
3. Set the app's minimum deployment to iOS 15 or later.

The generated project contains absolute paths. After moving the folder or updating PPSSPP, run the script again. Changes to the source files themselves need nothing.

**Simulator:** a generated project is for either devices or the simulator. `sh PPSSPPKit/generate.sh simulator` makes the one for the simulator, on an Apple Silicon Mac, in `PPSSPPKit/build-simulator`. Embed the one you need.

## Use it

```swift
import MetalKit
import PPSSPPKit

final class GameViewController: UIViewController, PSPEmulatorDelegate {
    private let emulator = PSPEmulator.shared
    private let gameView = MTKView()

    override func viewDidLoad() {
        super.viewDidLoad()
        gameView.frame = view.bounds
        gameView.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        view.addSubview(gameView)

        do {
            // Creates Documents/PPSSPP with everything the emulator needs in it. See below for other folders.
            try emulator.setUp(with: PSPConfiguration())
        } catch {
            print("Setup failed: \(error.localizedDescription)")
            return
        }
        emulator.delegate = self
        emulator.renderView = gameView

        emulator.loadInstalledGames { [emulator] games in
            for game in games {
                print(game.title, game.gameID)
            }
            if let first = games.first {
                emulator.boot(first)
            }
        }
    }

    func emulator(_ emulator: PSPEmulator, gameDidEndWithError error: Error?) {
        print("Game over: \(error?.localizedDescription ?? "it quit")")
    }
}
```

Your controls call `emulator.setButtons(.cross, pressed: true)` and `emulator.setAnalogStick(x:y:)`. `Include/PSPEmulator.h` describes the rest.

### Choose the folders

Everything goes in `Documents/PPSSPP` unless you say otherwise. Set the root folder, and any of the folders in it, before `setUp`:

```swift
let documents = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
let configuration = PSPConfiguration()
configuration.memoryStickURL = documents.appendingPathComponent("PSP Data")
configuration.setURL(documents.appendingPathComponent("Games"), for: .games)
configuration.setURL(documents.appendingPathComponent("Saves"), for: .saves)
try emulator.setUp(with: configuration)
```

| Folder | What's in it | Where it is if you don't set it |
| --- | --- | --- |
| `.games` | Disc images: ISO, CSO, CHD, PBP | `ISO` |
| `.homebrew` | Homebrew and downloadable content | `PSP/GAME` |
| `.saves` | What games save | `PSP/SAVEDATA` |
| `.saveStates` | Save states | `PSP/PPSSPP_STATE` |
| `.settings` | `ppsspp.ini`, settings of single games, logs | `PSP/SYSTEM` |
| `.cheats` | Cheat files | `PSP/Cheats` |
| `.textures` | Replacement textures | `PSP/TEXTURES` |
| `.plugins` | Plugins | `PSP/PLUGINS` |
| `.shaders` | Extra post-processing shaders | `PSP/SHADERS` |
| `.overlays` | Pictures around the game's | `PSP/OVERLAYS` |
| `.systemFiles` | Files from a PSP's flash memory | `PSP/NAND` |
| `.cache` | Compiled shaders, which can be deleted | the app's `Library/Caches/PPSSPPKit` |

- `emulator.url(for: .saves)` tells you where a folder is after setup.
- The folders are fixed once `setUp` succeeds. A change takes effect the next time the app starts.
- Pass the same folders on every launch, built from the current Documents folder as above. Don't store full paths, because iOS changes them when the app is updated.
- When you first set a folder, files in its usual place move there, except for games and the cache. Nothing is overwritten: files whose names are taken stay behind in a folder ending in `-old`.
- A folder can't be inside or around the usual place of one that you replace. `setUp` fails with an error that says which.
- The root folder has a symbolic link to each folder you replace, because PSP games expect the PSP's layout. Leave those in place. The root has to be on storage that supports links, which the app's own folders do.

### Up to your app

- **Where games go.** They're found anywhere in the root folder, or only in `.games` and `.homebrew` if you set `.games`, and in any `additionalGameFolderURLs`. To let people copy games in with the Files app, set `UIFileSharingEnabled` and `LSSupportsOpeningDocumentsInPlace` to YES in your app's Info.plist.
- **Keeping the screen on.** Set `UIApplication.shared.isIdleTimerDisabled` while a game runs.
- **Audio.** While a game runs, the framework sets the app's `AVAudioSession` category and activates it.

## Good to know

- **License.** PPSSPP is under the GPL, version 2 or later. An app that includes it has to be released under terms compatible with that, source code included.
- **Speed.** iOS doesn't let apps generate code, so PSP code is interpreted, which is slower than PPSSPP on other systems. If your app runs with a debugger attached, set `allowsJIT`.
- **App Store.** PPSSPP's audio code refers to the microphone, which the bridge never turns on. App Store checks may still ask for `NSMicrophoneUsageDescription` in your app's Info.plist.
- **Other emulators in the same app.** The static libraries in this project have names that end in `-ppsspp`, such as `libzstd-ppsspp.a`, so they don't get in the way of another project's when Xcode archives the app. They're linked into the framework, which shows the app nothing but the bridge's classes. Embed the framework and don't link any of these libraries to your app.
- **Debug builds.** The emulator is optimized in Debug too, because games are too slow otherwise. Run `sh PPSSPPKit/generate.sh -DPPSSPPKIT_DEBUG_CORE=ON` to turn that off.
- **Not included:** RetroAchievements, the camera, the microphone, GPS, and PPSSPP's own settings screens. Settings are read from `ppsspp.ini` in the `.settings` folder. There are no calls yet for save states, cheats, textures and the like: their folders work, but have to be put to use through `ppsspp.ini`.
