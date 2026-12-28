#!/bin/sh
# Downloads what PPSSPP's zip leaves out and generates PPSSPPKit.xcodeproj.
#
# Usage: generate.sh [simulator] [CMake options]
#
# The project is for iPhones and iPads, in the build folder, or for the simulator on an Apple Silicon Mac, in
# build-simulator. An Xcode project embeds one or the other.

set -eu

here=$(cd "$(dirname "$0")" && pwd)
build="$here/build"
if [ "${1:-}" = simulator ]; then
	shift
	build="$here/build-simulator"
	set -- -DIOS_PLATFORM=SIMULATOR "$@"
fi

if ! command -v cmake >/dev/null; then
	echo "CMake isn't installed. Get it from https://cmake.org/download/ or with: brew install cmake" >&2
	exit 1
fi

sh "$here/fetch_submodules.sh"
cmake -S "$here" -B "$build" -G Xcode -Wno-dev "$@"

# CMake names the framework's executable as the target's product. Xcode does the same with the framework itself,
# and that's what the app has to embed. The names of the libraries it makes of CMake's object libraries need to
# match their product names, which CMakeLists.txt sets.
project="$build/PPSSPPKit.xcodeproj/project.pbxproj"
sed 's|path = "\{0,1\}PPSSPPKit\.framework/PPSSPPKit"\{0,1\};|path = PPSSPPKit.framework;|
/-ppsspp\.a/!s|path = "\{0,1\}lib\([^"/;]*\)\.a"\{0,1\}; sourceTree = BUILT_PRODUCTS_DIR;|path = "lib\1-ppsspp.a"; sourceTree = BUILT_PRODUCTS_DIR;|' "$project" > "$project.new"
mv "$project.new" "$project"
if ! grep -q 'path = PPSSPPKit\.framework;' "$project"; then
	echo "The generated project isn't as expected: it has no PPSSPPKit.framework product." >&2
	exit 1
fi

echo
echo "Now drag this into your app's Xcode project:"
echo "  $build/PPSSPPKit.xcodeproj"
