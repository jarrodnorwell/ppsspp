// PPSSPPKit: embeds the PPSSPP core in another app. GPL 2.0 or later, like PPSSPP.
//
// Finds games and reads their titles and icons. Based on UI/GameInfoCache.cpp.

#include "ppsspp_config.h"

#include <algorithm>
#include <memory>
#include <set>

#include "Common/File/DirListing.h"
#include "Common/File/FileUtil.h"
#include "Common/File/Path.h"
#include "Common/Log.h"
#include "Common/StringUtils.h"
#include "Core/ELF/PBPReader.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/FileSystems/BlockDevices.h"
#include "Core/FileSystems/ISOFileSystem.h"
#include "Core/Loaders.h"
#include "Core/System.h"

#include "PSPEngine.h"

namespace pspkit {

static constexpr int MAX_SCAN_DEPTH = 4;
static constexpr s64 MAX_METADATA_SIZE = 16 * 1024 * 1024;

static bool ReadDiscFile(IFileSystem &disc, const std::string &name, std::string *contents) {
	const PSPFileInfo info = disc.GetFileInfo(name);
	if (!info.exists || info.size <= 0 || info.size > MAX_METADATA_SIZE) {
		return false;
	}
	const int handle = disc.OpenFile(name, FILEACCESS_READ);
	if (handle < 0) {
		return false;
	}
	contents->resize((size_t)info.size);
	const size_t bytesRead = disc.ReadFile(handle, (u8 *)&(*contents)[0], info.size);
	disc.CloseFile(handle);
	if (bytesRead != (size_t)info.size) {
		contents->clear();
		return false;
	}
	return true;
}

static void ApplyParamSFO(const ParamSFOData &sfo, GameEntry *game) {
	game->title = SanitizeString(sfo.GetValueString("TITLE"), StringRestriction::NoLineBreaksOrSpecials);
	game->gameID = sfo.GetValueString("DISC_ID");
	game->version = sfo.GetValueString("DISC_VERSION");
	game->region = std::string(GameRegionToString(DetectGameRegionFromID(game->gameID)));
}

static bool ReadPBP(FileLoader *loader, GameEntry *game) {
	PBPReader pbp(loader);
	if (!pbp.IsValid()) {
		// An EBOOT.PBP that's really a bare ELF. It runs, it just can't say what it is.
		return pbp.IsELF();
	}
	std::vector<u8> sfoData;
	ParamSFOData sfo;
	if (pbp.GetSubFile(PBP_PARAM_SFO, &sfoData) && sfo.ReadSFO(sfoData)) {
		ApplyParamSFO(sfo, game);
		// Installed homebrew has no disc.
		game->isHomebrew = game->gameID.empty() || !sfo.GetValueInt("DISC_TOTAL");
	}
	if (pbp.GetSubFileSize(PBP_ICON0_PNG) > 0) {
		pbp.GetSubFileAsString(PBP_ICON0_PNG, &game->iconPNG);
	}
	return true;
}

static bool ReadISO(FileLoader *loader, GameEntry *game) {
	std::string error;
	std::shared_ptr<BlockDevice> device(ConstructBlockDevice(loader, &error));
	if (!device) {
		WARN_LOG(Log::Loader, "Can't read '%s': %s", game->path.c_str(), error.c_str());
		return false;
	}
	SequentialHandleAllocator handles;
	ISOFileSystem disc(&handles, device);
	std::string sfoData;
	ParamSFOData sfo;
	if (ReadDiscFile(disc, "/PSP_GAME/PARAM.SFO", &sfoData) && sfo.ReadSFO((const u8 *)sfoData.data(), sfoData.size())) {
		ApplyParamSFO(sfo, game);
	}
	ReadDiscFile(disc, "/PSP_GAME/ICON0.PNG", &game->iconPNG);
	return true;
}

static bool ReadGame(const Path &path, GameEntry *game) {
	std::unique_ptr<FileLoader> loader(ConstructFileLoader(path));
	if (!loader || !loader->Exists()) {
		return false;
	}
	game->path = path.ToString();

	std::string error;
	switch (Identify_File(loader.get(), &error)) {
	case IdentifiedFileType::PSP_PBP_DIRECTORY:
	{
		loader.reset(ConstructFileLoader(ResolvePBPFile(path)));
		if (!loader || !loader->Exists() || !ReadPBP(loader.get(), game)) {
			return false;
		}
		game->sizeInBytes = File::ComputeRecursiveDirectorySize(ResolvePBPDirectory(path));
		break;
	}
	case IdentifiedFileType::PSP_PBP:
		if (!ReadPBP(loader.get(), game)) {
			return false;
		}
		game->sizeInBytes = loader->FileSize();
		break;
	case IdentifiedFileType::PSP_ISO:
	case IdentifiedFileType::PSP_ISO_NP:
		if (!ReadISO(loader.get(), game)) {
			return false;
		}
		game->sizeInBytes = loader->FileSize();
		break;
	default:
		// Something else with a familiar extension, like a PS1 or PS2 disc.
		return false;
	}

	if (game->isHomebrew || game->gameID.empty()) {
		// The same ID the core will make up, so it matches the game's save states and settings.
		game->gameID = ParamSFOData().GenerateFakeID(path);
		game->isHomebrew = true;
		game->region = std::string(GameRegionToString(GameRegion::HOMEBREW));
	}
	if (game->title.empty()) {
		game->title = path.GetFilename();
	}
	return true;
}

static bool HasGameExtension(const std::string &name) {
	return endsWithNoCase(name, ".iso") || endsWithNoCase(name, ".cso") || endsWithNoCase(name, ".chd") || endsWithNoCase(name, ".pbp");
}

static void Scan(const Path &dir, const std::set<std::string> &skip, int depth, std::vector<Path> *found) {
	std::vector<File::FileInfo> files;
	File::GetFilesInDir(dir, &files);
	for (const File::FileInfo &file : files) {
		if (file.name.empty() || file.name[0] == '.') {
			continue;
		}
		if (!file.isDirectory) {
			if (HasGameExtension(file.name)) {
				found->push_back(file.fullName);
			}
		} else if (File::Exists(file.fullName / "EBOOT.PBP")) {
			found->push_back(file.fullName);
		} else if (depth > 0 && !skip.count(ResolvePath(file.fullName.ToString()))) {
			Scan(file.fullName, skip, depth - 1, found);
		}
	}
}

std::vector<GameEntry> Engine::ListGames() const {
	if (!initialized_) {
		return {};
	}
	// Of PPSSPP's own tree, only PSP/GAME has games in it. The rest is saves, caches and the like, which may be
	// among the games if the host put them there.
	std::set<std::string> skip{ ResolvePath(GetSysDirectory(DIRECTORY_PSP).ToString()) };
	for (const auto &[folder, dir] : config_.folders) {
		if (folder != Folder::Games) {
			skip.insert(ResolvePath(dir));
		}
	}
	std::vector<Path> paths;
	Scan(GetSysDirectory(DIRECTORY_GAME), {}, 1, &paths);
	// A games folder of the host's own is the only one. Otherwise, games can be anywhere on the memory stick.
	const auto customGames = config_.folders.find(Folder::Games);
	Scan(Path(customGames != config_.folders.end() ? customGames->second : config_.memoryStickDir), skip, MAX_SCAN_DEPTH, &paths);
	for (const std::string &dir : config_.extraGameDirs) {
		Scan(Path(dir), skip, MAX_SCAN_DEPTH, &paths);
	}

	// The folders may overlap.
	std::set<std::string> seen;
	std::vector<GameEntry> games;
	for (const Path &path : paths) {
		GameEntry game;
		if (seen.insert(ResolvePath(path.ToString())).second && ReadGame(path, &game)) {
			games.push_back(std::move(game));
		}
	}
	std::sort(games.begin(), games.end(), [](const GameEntry &a, const GameEntry &b) {
		const int order = strcasecmp(a.title.c_str(), b.title.c_str());
		return order != 0 ? order < 0 : a.path < b.path;
	});
	return games;
}

}  // namespace pspkit
