// PPSSPPKit: embeds the PPSSPP core in another app. GPL 2.0 or later, like PPSSPP.
//
// Lets the host keep parts of the memory stick in folders of its own. Games reach these through ms0:, and the
// core through GetSysDirectory(), which both expect the PSP's layout under a single root. So the root always has
// that layout, with a symbolic link in place of each folder that's somewhere else.
//
// The links are made again on every launch, because iOS moves the app's container when the app is updated.

#include "ppsspp_config.h"

#include <algorithm>
#include <filesystem>
#include <system_error>

#include "Common/File/FileUtil.h"
#include "Common/File/Path.h"
#include "Common/Log.h"
#include "Core/Config.h"
#include "Core/Util/PathUtil.h"

#include "PSPEngine.h"

namespace fs = std::filesystem;

namespace pspkit {

struct LinkedFolder {
	Folder folder;
	PSPDirectories directory;
};

static const LinkedFolder linkedFolders[] = {
	{ Folder::Homebrew, DIRECTORY_GAME },
	{ Folder::Saves, DIRECTORY_SAVEDATA },
	{ Folder::SaveStates, DIRECTORY_SAVESTATE },
	{ Folder::Settings, DIRECTORY_SYSTEM },
	{ Folder::Cheats, DIRECTORY_CHEATS },
	{ Folder::Textures, DIRECTORY_TEXTURES },
	{ Folder::Plugins, DIRECTORY_PLUGINS },
	{ Folder::Shaders, DIRECTORY_CUSTOM_SHADERS },
	{ Folder::Overlays, DIRECTORY_CUSTOM_OVERLAYS },
	{ Folder::SystemFiles, DIRECTORY_NAND },
};

static fs::path ToFS(const std::string &path) {
	fs::path result = fs::path(path).lexically_normal();
	// "a/b/" has an empty filename, which gets in the way below.
	return result.has_filename() ? result : result.parent_path();
}

// Works for paths that don't exist yet, too.
static fs::path Resolve(const fs::path &path) {
	std::error_code error;
	const fs::path resolved = fs::weakly_canonical(path, error);
	return error ? path : resolved;
}

static bool IsSameOrInside(const fs::path &path, const fs::path &parent) {
	return std::mismatch(parent.begin(), parent.end(), path.begin(), path.end()).first == parent.end();
}

std::string ResolvePath(const std::string &path) {
	return Resolve(ToFS(path)).string();
}

// Also from one volume to another. If it fails, the original is still there.
static bool MoveEntry(const fs::path &from, const fs::path &to) {
	std::error_code error;
	fs::rename(from, to, error);
	if (!error) {
		return true;
	}
	// Under another name until it's complete, so that half a copy can't be mistaken for the real thing.
	const fs::path partial = to.parent_path() / ("." + to.filename().string() + ".partial");
	fs::remove_all(partial, error);
	fs::copy(from, partial, fs::copy_options::recursive | fs::copy_options::copy_symlinks, error);
	if (!error) {
		fs::rename(partial, to, error);
	}
	if (error) {
		std::error_code ignored;
		fs::remove_all(partial, ignored);
		return false;
	}
	fs::remove_all(from, error);
	return true;
}

// Moves what's in the standard folder to the host's, which wins if both have something by the same name. The
// standard folder is then out of the way: removed, or renamed if anything is left in it.
static bool VacateFolder(const fs::path &standard, const fs::path &custom, std::string *message) {
	std::error_code error;
	if (!fs::exists(standard, error)) {
		return true;
	}
	std::vector<fs::path> entries;
	for (fs::directory_iterator it(standard, error), end; !error && it != end; it.increment(error)) {
		entries.push_back(it->path());
	}
	if (error) {
		*message = "Couldn't read " + standard.string() + ": " + error.message();
		return false;
	}
	for (const fs::path &entry : entries) {
		const fs::path destination = custom / entry.filename();
		if (fs::exists(fs::symlink_status(destination, error))) {
			// Only goes if it's an empty folder.
			if (fs::is_directory(fs::symlink_status(entry, error))) {
				fs::remove(entry, error);
			}
		} else if (!MoveEntry(entry, destination)) {
			*message = "Couldn't move " + entry.string() + " to " + custom.string();
			return false;
		}
	}
	if (fs::remove(standard, error)) {
		return true;
	}
	fs::path leftovers;
	int number = 1;
	do {
		leftovers = standard.string() + "-old" + (number > 1 ? std::to_string(number) : "");
		number++;
	} while (fs::exists(fs::symlink_status(leftovers, error)));
	fs::rename(standard, leftovers, error);
	if (error) {
		*message = "Couldn't rename " + standard.string() + ": " + error.message();
		return false;
	}
	WARN_LOG(Log::System, "%s has files by the same names, so the ones that were in use are now in %s", custom.c_str(), leftovers.c_str());
	return true;
}

bool SetUpFolders(const EngineConfig &config, std::string *message) {
	struct Replacement {
		fs::path standard;
		fs::path custom;
	};
	std::vector<Replacement> replacements;
	std::error_code error;

	const fs::path pspFolder = GetSysDirectory(DIRECTORY_PSP).ToString();
	if (!File::CreateFullPath(Path(pspFolder.string()))) {
		*message = "Couldn't create the folder " + pspFolder.string();
		return false;
	}

	// First, remove all links from the last launch, so none of the paths below lead through one.
	for (const LinkedFolder &linked : linkedFolders) {
		const fs::path standard = GetSysDirectory(linked.directory).ToString();
		if (fs::is_symlink(fs::symlink_status(standard, error)) && !fs::remove(standard, error)) {
			*message = "Couldn't replace " + standard.string() + ": " + error.message();
			return false;
		}
	}

	for (const LinkedFolder &linked : linkedFolders) {
		const auto found = config.folders.find(linked.folder);
		if (found == config.folders.end()) {
			continue;
		}
		const Replacement replacement{ ToFS(GetSysDirectory(linked.directory).ToString()), ToFS(found->second) };
		if (Resolve(replacement.custom) != Resolve(replacement.standard)) {
			replacements.push_back(replacement);
		}
	}

	// A link to a folder around it would go in circles, and one inside another's old place would get lost.
	for (const Replacement &a : replacements) {
		const fs::path custom = Resolve(a.custom);
		for (const Replacement &b : replacements) {
			const fs::path standard = Resolve(b.standard);
			if (IsSameOrInside(custom, standard) || IsSameOrInside(standard, custom)) {
				*message = "The folder " + a.custom.string() + " can't be used, because it's inside or around " + b.standard.string() + ", which is being replaced";
				return false;
			}
		}
	}

	for (const Replacement &replacement : replacements) {
		File::CreateFullPath(Path(replacement.custom.string()));
		if (!fs::is_directory(replacement.custom, error)) {
			*message = "Couldn't create the folder " + replacement.custom.string();
			return false;
		}
		if (!VacateFolder(replacement.standard, replacement.custom, message)) {
			return false;
		}
		fs::create_directory_symlink(replacement.custom, replacement.standard, error);
		if (error) {
			*message = "Couldn't link " + replacement.standard.string() + " to " + replacement.custom.string() + ": " + error.message();
			return false;
		}
	}
	return true;
}

std::string Engine::FolderPath(Folder folder) const {
	if (!initialized_) {
		return "";
	}
	const auto found = config_.folders.find(folder);
	if (found != config_.folders.end()) {
		return found->second;
	}
	for (const LinkedFolder &linked : linkedFolders) {
		if (linked.folder == folder) {
			return GetSysDirectory(linked.directory).ToString();
		}
	}
	return folder == Folder::Games ? (Path(config_.memoryStickDir) / "ISO").ToString() : config_.cacheDir;
}

std::string Engine::ToMemoryStickPath(const std::string &path) const {
	const auto found = config_.folders.find(Folder::Homebrew);
	if (found == config_.folders.end()) {
		return path;
	}
	const fs::path homebrew = Resolve(ToFS(found->second));
	const fs::path resolved = Resolve(ToFS(path));
	if (resolved == homebrew || !IsSameOrInside(resolved, homebrew)) {
		return path;
	}
	return (GetSysDirectory(DIRECTORY_GAME) / resolved.lexically_relative(homebrew).string()).ToString();
}

}  // namespace pspkit
