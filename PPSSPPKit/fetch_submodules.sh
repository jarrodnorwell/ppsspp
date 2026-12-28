#!/bin/sh
# Fetches the libraries PPSSPP keeps in Git submodules, which GitHub's zip downloads leave out: only the ones
# PPSSPPKit needs, at the versions PPSSPP commit 29f0a23d470b (the one this was written for) uses.
#
# In a Git clone of PPSSPP, this lets Git do it, which gets the right versions for that clone.
#
# Usage: fetch_submodules.sh [PPSSPP source folder]

set -eu

root=$(cd "${1:-$(dirname "$0")/..}" && pwd)
cd "$root"
if [ ! -f Core/CMakeLists.txt ]; then
	echo "$root isn't a PPSSPP source folder" >&2
	exit 1
fi

paths="ext/OpenXR-SDK ext/SPIRV-Cross ext/aemu_postoffice ext/armips ext/cpu_features ext/glslang ext/libchdr ext/lua
	ext/miniupnp ext/nanosvg ext/rapidjson ext/rcheevos ext/zstd"

if [ -e .git ]; then
	# shellcheck disable=SC2086
	git submodule update --init --jobs 4 -- $paths
	git -C ext/armips submodule update --init -- ext/filesystem
	echo "Done."
	exit 0
fi

fetch() {  # path, repository, commit
	if [ -n "$(ls -A "$1" 2>/dev/null)" ]; then
		if [ ! -d "$1/.git" ] || [ "$(git -C "$1" rev-parse -q --verify HEAD 2>/dev/null || true)" = "$3" ]; then
			echo "$1 is already there"
			return
		fi
	fi
	echo "Fetching $1"
	mkdir -p "$1"
	git init -q "$1"
	git -C "$1" fetch -q --depth 1 "https://github.com/$2.git" "$3"
	git -C "$1" checkout -q --detach FETCH_HEAD
}

fetch ext/OpenXR-SDK             KhronosGroup/OpenXR-SDK   be392bf6949adeeabad5082aa79d12aacbda781f
fetch ext/SPIRV-Cross            KhronosGroup/SPIRV-Cross  f11ba9f0b21ba8fc15153d50a2a1ae31ab1cf8f7
fetch ext/aemu_postoffice        Kethen/aemu_postoffice    530b83579ca555b8ed8a01b787207aadb4933dba
fetch ext/armips                 Kingcom/armips            62adab4ef30da765f5cf22a451eb08a59c54dc8b
fetch ext/armips/ext/filesystem  Kingcom/filesystem        3f1c185ab414e764c694b8171d1c4d8c5c437517
fetch ext/cpu_features           google/cpu_features       fd4ffc1632db7b4e763bd28ffa6fc9d761cf3587
fetch ext/glslang                hrydgard/glslang          50e0708ec3a5c16020c4f845c654b80b8edb80bd
fetch ext/libchdr                rtissera/libchdr          47d794151b2b64f6aba60304e6480f4f5a2bc24b
fetch ext/lua                    hrydgard/ppsspp-lua       7648485f14e8e5ee45e8e39b1eb4d3206dbd405a
fetch ext/miniupnp               miniupnp/miniupnp         27d13ca9beeb5541f5fbf11959dced03dac39972
fetch ext/nanosvg                hrydgard/nanosvg          478dbb8f7ed11c3d9b20b3986a8ee2283f483ef7
fetch ext/rapidjson              Tencent/rapidjson         73063f5002612c6bf64fe24f851cd5cc0d83eef9
fetch ext/rcheevos               RetroAchievements/rcheevos eea6461f172d37d36b0d56568f13a505e0a9fd86
fetch ext/zstd                   facebook/zstd             916e8e70b33317d469a41ee837e47317807815c8
echo "Done."
