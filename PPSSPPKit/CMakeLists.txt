# Generates PPSSPPKit.xcodeproj: the PPSSPP emulator core as a dynamic iOS framework with no UI, to be
# embedded in another app's Xcode project.
#
# Put this folder in the root of the PPSSPP source tree, then, on a Mac:
#
#   sh PPSSPPKit/generate.sh
#
# and drag PPSSPPKit/build/PPSSPPKit.xcodeproj into the app's project. See README.md. The script runs CMake on
# this file with the Xcode generator, and passes on its arguments.
#
# Options:
#   -DIOS_PLATFORM=SIMULATOR     For the arm64 simulator. generate.sh puts it in build-simulator.
#   -DPPSSPP_ROOT=<path>         If this folder isn't in the PPSSPP source tree.
#   -DPPSSPPKIT_BUNDLE_ID=<id>   The framework's bundle identifier.
#   -DPPSSPPKIT_DEBUG_CORE=ON    Build the core without optimization in Debug. Too slow to play.
#   -DPPSSPPKIT_CORE_ONLY=ON     Only the core and the portable part of the bridge, as static
#                                libraries for the current machine. For testing.

cmake_minimum_required(VERSION 3.20)

set(PPSSPP_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." CACHE PATH "The PPSSPP source tree")
get_filename_component(PPSSPP_ROOT "${PPSSPP_ROOT}" ABSOLUTE)
option(PPSSPPKIT_CORE_ONLY "Build only the platform-independent part, for this machine" OFF)
option(PPSSPPKIT_DEBUG_CORE "Don't optimize the emulator core in Debug builds" OFF)
set(PPSSPPKIT_BUNDLE_ID "org.ppsspp.ppssppkit" CACHE STRING "The framework's bundle identifier")

if(NOT EXISTS "${PPSSPP_ROOT}/Core/CMakeLists.txt")
	message(FATAL_ERROR "There's no PPSSPP source in ${PPSSPP_ROOT}. Set PPSSPP_ROOT.")
endif()

# GitHub's zip downloads leave out the submodules.
foreach(file
		OpenXR-SDK/include
		SPIRV-Cross/CMakeLists.txt
		aemu_postoffice/client
		armips/CMakeLists.txt
		cpu_features/CMakeLists.txt
		glslang/CMakeLists.txt
		libchdr/CMakeLists.txt
		lua/lua.h
		miniupnp/miniupnpc
		nanosvg/src
		rapidjson/include
		rcheevos/include
		zstd/lib)
	if(NOT EXISTS "${PPSSPP_ROOT}/ext/${file}")
		message(FATAL_ERROR "ext/${file} is missing from the PPSSPP source. Run sh PPSSPPKit/generate.sh, or PPSSPPKit/fetch_submodules.sh before CMake.")
	endif()
endforeach()

if(NOT PPSSPPKIT_CORE_ONLY AND NOT CMAKE_TOOLCHAIN_FILE)
	set(CMAKE_TOOLCHAIN_FILE "${PPSSPP_ROOT}/cmake/Toolchains/ios.cmake" CACHE FILEPATH "The iOS toolchain")
endif()

project(PPSSPPKit C CXX)
enable_language(ASM)

if(NOT PPSSPPKIT_CORE_ONLY AND NOT IOS)
	message(FATAL_ERROR "PPSSPPKit builds for iOS. Delete the build folder and configure again without setting a toolchain.")
endif()

# PPSSPP's CMake files find ext through CMAKE_SOURCE_DIR, which is this folder, and CMake sets it anew in
# every subdirectory. So the libraries have to be reachable from here.
file(CREATE_LINK "${PPSSPP_ROOT}/ext" "${CMAKE_CURRENT_LIST_DIR}/ext" SYMBOLIC)

list(APPEND CMAKE_MODULE_PATH "${PPSSPP_ROOT}/cmake/Modules")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
	set(CMAKE_BUILD_TYPE Release)
endif()

include(GNUInstallDirs)
include(FindThreads)
include(CheckSymbolExists)

# ---- What PPSSPP's root CMakeLists.txt would set up. It can't be used directly, since it always adds the
# ---- app and its UI.

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
	set(CLANG ON)
endif()
if(CMAKE_OSX_ARCHITECTURES MATCHES "arm64" OR (NOT CMAKE_OSX_ARCHITECTURES AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)"))
	set(ARM64 ON)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)")
	set(X86 ON)
	set(X86_64 ON)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
	set(MACOSX ON)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	set(LINUX ON)
endif()

set(VULKAN ON)  # Shared code that Metal uses too. Nothing links to Vulkan.
set(USING_EGL OFF)
set(LIBRETRO OFF)
set(HEADLESS OFF)
set(USE_DISCORD OFF)
set(USE_MINIUPNPC ON)
set(HTTPS_NOT_AVAILABLE ON)
set(MOBILE_DEVICE ON)
set(USE_FFMPEG ON)
set(BUILD_BUNDLED_FFMPEG ON)
if(IOS)
	set(NO_OPENGL ON)
	set(CMAKE_OSX_DEPLOYMENT_TARGET ${IPHONEOS_DEPLOYMENT_TARGET})
else()
	find_package(OpenGL REQUIRED)
	find_package(X11)
endif()

add_compile_definitions(
	__STDC_CONSTANT_MACROS
	HTTPS_NOT_AVAILABLE
	MOBILE_DEVICE
	PNG_ARM_NEON_OPT=0
)
add_compile_options(
	-Wall
	-Werror=return-type
	-Wformat
	-Wno-unused-function
	-Wno-sign-compare
	-Wno-unused-but-set-variable
	"$<$<COMPILE_LANGUAGE:CXX>:-Wno-reorder>"
	-Wno-unknown-pragmas
	-Wno-unused-value
	-Wno-unused-variable
	-Wno-multichar
	-Wno-error=incompatible-pointer-types
	-fno-strict-aliasing
	-fno-math-errno
)
if(CLANG)
	add_compile_definitions(_LIBCPP_REMOVE_TRANSITIVE_INCLUDES)
	add_compile_options(
		-Wno-deprecated-declarations
		-Wno-missing-braces
		-Wno-nullability-completeness
		-Wno-tautological-pointer-compare
		-Wno-deprecated-register
		-Wno-sign-conversion
		-Wno-shorten-64-to-32
	)
endif()
if(IOS)
	add_compile_options(-Wno-deprecated-builtins)
else()
	add_compile_definitions(_XOPEN_SOURCE=700 _XOPEN_SOURCE_EXTENDED __BSD_VISIBLE=1 _BSD_SOURCE _DEFAULT_SOURCE _LARGEFILE64_SOURCE=1 _FILE_OFFSET_BITS=64)
	set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

# Objective-C has one namespace for the whole app, whatever a framework exports. The bridge's own classes start
# with PSP already.
if(IOS)
	foreach(class AppleBatteryClient DocumentPickerDelegate MetalPipelineState MetalShaderFunction)
		add_compile_definitions(${class}=PPSSPP${class})
	endforeach()
endif()

# Unoptimized, the interpreter runs at a few frames per second, so Debug only means that for the bridge.
if(PPSSPPKIT_DEBUG_CORE)
	add_compile_definitions("$<$<CONFIG:Debug>:_DEBUG>")
else()
	set(CMAKE_C_FLAGS_DEBUG "-g -O2 -DNDEBUG")
	set(CMAKE_CXX_FLAGS_DEBUG "-g -O2 -DNDEBUG")
endif()

check_symbol_exists(getauxval sys/auxv.h HAVE_GETAUXVAL)
if(HAVE_GETAUXVAL)
	add_compile_definitions(HAVE_GETAUXVAL)
endif()

if(CMAKE_GENERATOR STREQUAL "Xcode")
	# One scheme, for the framework. CMake would make one for each library.
	set(CMAKE_XCODE_GENERATE_SCHEME NO)
	set(CMAKE_XCODE_SCHEME_ENABLE_GPU_API_VALIDATION FALSE)
	set(CMAKE_XCODE_SCHEME_ENABLE_GPU_FRAME_CAPTURE_MODE DISABLED)
	# No ZERO_CHECK target, which would rerun CMake from inside the app's build.
	set(CMAKE_SUPPRESS_REGENERATION ON)
	# CMake would write down the path of the current SDK, which can change with an update of Xcode.
	set(CMAKE_XCODE_ATTRIBUTE_SDKROOT ${IOS_SDK_NAME})
	set(CMAKE_XCODE_ATTRIBUTE_SUPPORTED_PLATFORMS ${IOS_SDK_NAME})
	# The app signs the framework when it embeds it.
	set(CMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED NO)
	set(CMAKE_XCODE_ATTRIBUTE_ENABLE_BITCODE NO)
	set(CMAKE_XCODE_ATTRIBUTE_SKIP_INSTALL YES)
	# Archiving strips every target, which would leave nothing for the framework's dSYM.
	set(CMAKE_XCODE_ATTRIBUTE_STRIP_INSTALLED_PRODUCT NO)
	add_compile_options($<$<CONFIG:Release>:-g>)
endif()

set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

include_directories(BEFORE "${PPSSPP_ROOT}/ext/ffmpeg")
include_directories(
	"${PPSSPP_ROOT}/ext/glslang"
	"${PPSSPP_ROOT}/ext/glew"
	"${PPSSPP_ROOT}"
)

# Called by the CMake files below, to sort files into groups in the IDE.
macro(setup_target_project TargetName ProjectDir)
	get_property(targetSources TARGET "${TargetName}" PROPERTY SOURCES)
	foreach(source ${targetSources})
		get_filename_component(sourceAbsolute "${source}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
		file(RELATIVE_PATH sourceRelative "${CMAKE_CURRENT_SOURCE_DIR}" "${sourceAbsolute}")
		get_filename_component(sourceGroup "${sourceRelative}" DIRECTORY)
		if(NOT sourceGroup MATCHES "^\\.\\.")
			string(REPLACE "/" "\\" sourceGroup "${sourceGroup}")
			source_group("${sourceGroup}" FILES ${source})
		endif()
	endforeach()
endmacro()

# ---- The core and the libraries it uses.

add_subdirectory("${PPSSPP_ROOT}/ext" ext)
target_compile_options(udis86 PRIVATE -O2)
target_compile_options(cityhash PRIVATE -O2)

# Not before ext: FFmpeg would find libzip's config.h instead of its own.
include_directories(
	"${PPSSPP_ROOT}/ext/OpenXR-SDK/include"
	"${PPSSPP_ROOT}/ext"
	"${PPSSPP_ROOT}/Common"
	"${PPSSPP_ROOT}/ext/zstd/lib"
	"${PPSSPP_ROOT}/ext/libchdr/include"
	"${PPSSPP_ROOT}/ext/libzip"
	"${PPSSPP_ROOT}/ext/libpng17"
)

# iOS has a zlib of its own. 1.2.9 for uncompress2.
find_package(ZLIB 1.2.9)
if(ZLIB_FOUND)
	include_directories(${ZLIB_INCLUDE_DIR})
	add_compile_definitions(SHARED_ZLIB)
else()
	file(GLOB zlibSources "${PPSSPP_ROOT}/ext/zlib/*.c")
	add_library(zlib STATIC ${zlibSources})
	include_directories("${PPSSPP_ROOT}/ext/zlib")
	set(ZLIB_LIBRARY zlib)
endif()

file(GLOB zipSources "${PPSSPP_ROOT}/ext/libzip/*.c")
list(FILTER zipSources EXCLUDE REGEX "(win32|uwp)")
add_library(libzip STATIC ${zipSources})
target_compile_definitions(libzip PRIVATE HAVE_STDBOOL_H)
set(LIBZIP_LIBRARY libzip)

file(GLOB pngSources "${PPSSPP_ROOT}/ext/libpng17/*.c")
list(FILTER pngSources EXCLUDE REGEX "pngtest\\.c$")
if(ARM64)
	list(APPEND pngSources
		"${PPSSPP_ROOT}/ext/libpng17/arm/arm_init.c"
		"${PPSSPP_ROOT}/ext/libpng17/arm/filter_neon_intrinsics.c")
endif()
add_library(png17 STATIC ${pngSources})
set(PNG_LIBRARIES png17)
if(NOT IOS)
	target_link_libraries(png17 m)
	set(RT_LIB rt)
endif()

set(GlslangLibs glslang OGLCompiler OSDependent SPIRV spirv-cross-glsl spirv-cross-msl)

# Written by a build step too, but Xcode wants it to exist before that.
execute_process(COMMAND "${CMAKE_COMMAND}" "-DOUTPUT_DIR=${CMAKE_BINARY_DIR}" -P "${CMAKE_CURRENT_LIST_DIR}/git-version.cmake")

add_subdirectory("${PPSSPP_ROOT}/Common" Common)
add_subdirectory("${PPSSPP_ROOT}/ext/zstd-build" zstd-build)
add_subdirectory("${PPSSPP_ROOT}/GPU" GPU)
add_subdirectory("${PPSSPP_ROOT}/Core" Core)

# Xcode puts the static libraries of all projects in one folder when it archives an app. Another emulator in the
# same app may well bring its own zstd or glslang, so ours get names of their own.
function(rename_static_libraries directory)
	get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
	foreach(target ${targets})
		get_target_property(type ${target} TYPE)
		if(type STREQUAL "STATIC_LIBRARY")
			get_target_property(name ${target} OUTPUT_NAME)
			if(NOT name)
				set(name ${target})
			endif()
			set_target_properties(${target} PROPERTIES OUTPUT_NAME "${name}-ppsspp" DEBUG_POSTFIX "")
		elseif(type STREQUAL "OBJECT_LIBRARY")
			# Not a library to CMake, but Xcode makes one of it all the same.
			set_target_properties(${target} PROPERTIES XCODE_ATTRIBUTE_PRODUCT_NAME "${target}-ppsspp")
		endif()
	endforeach()
	get_property(subdirectories DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
	foreach(subdirectory ${subdirectories})
		rename_static_libraries("${subdirectory}")
	endforeach()
endfunction()
rename_static_libraries("${CMAKE_CURRENT_SOURCE_DIR}")

# ---- The bridge.

set(engineSources
	Sources/PSPEngine.cpp
	Sources/PSPEngine.h
	Sources/PSPFolders.cpp
	Sources/PSPGameList.cpp
	Sources/PSPHost.cpp
	Sources/PSPHost.h
)

if(PPSSPPKIT_CORE_ONLY)
	add_library(PSPEngine STATIC ${engineSources})
	target_include_directories(PSPEngine PUBLIC Sources)
	target_link_libraries(PSPEngine PUBLIC Core)
	return()
endif()

# The files the core reads at run time. PPSSPP's images, themes and sounds for its own UI stay behind. So does
# everything of another type, and permission to execute: signing takes a script such as shaders/smiley.py for code.
set(stagedAssets "${CMAKE_BINARY_DIR}/assets")
file(REMOVE_RECURSE "${stagedAssets}")
file(COPY "${PPSSPP_ROOT}/assets/" DESTINATION "${stagedAssets}"
	FILE_PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ
	FILES_MATCHING
	PATTERN "*.ini"
	PATTERN "*.json"
	PATTERN "*.csv"
	PATTERN "*.meta"
	PATTERN "*.zim"
	PATTERN "*.ttf"
	PATTERN "*.pgf"
	PATTERN "*.fsh"
	PATTERN "*.vsh"
	PATTERN "*.csh"
	PATTERN "ui_images" EXCLUDE
	PATTERN "themes" EXCLUDE
	PATTERN "debugger" EXCLUDE
	PATTERN "upload" EXCLUDE
	PATTERN "mime" EXCLUDE
	PATTERN "font_atlas.*" EXCLUDE
	PATTERN "asciifont_atlas.*" EXCLUDE
	PATTERN "cheats.json" EXCLUDE
	PATTERN "tex_smiley_2x.csh" EXCLUDE)

set(publicHeaders
	Include/PPSSPPKit.h
	Include/PSPEmulator.h
)
set(objcSources
	Sources/PSPEmulator.mm
	Sources/PSPTextDrawer.mm
	"${PPSSPP_ROOT}/ios/iOSCoreAudio.mm"
)
set_source_files_properties(${objcSources} PROPERTIES COMPILE_FLAGS -fobjc-arc)
set(resources
	"${stagedAssets}"
	"${PPSSPP_ROOT}/ios/PrivacyInfo.xcprivacy"
)

add_library(PPSSPPKit SHARED ${publicHeaders} ${engineSources} ${objcSources} ${resources} Resources/PPSSPPKit.exp)
source_group("Public" FILES ${publicHeaders})
source_group("Bridge" FILES ${engineSources} ${objcSources})
source_group("Resources" FILES ${resources} Resources/PPSSPPKit.exp)

target_include_directories(PPSSPPKit PRIVATE Include Sources)
target_link_libraries(PPSSPPKit PRIVATE
	Core
	iconv
	"-framework AVFoundation"
	"-framework AudioToolbox"
	"-framework CoreGraphics"
	"-framework CoreMedia"
	"-framework CoreText"
	"-framework CoreVideo"
	"-framework Foundation"
	"-framework IOSurface"
	"-framework Metal"
	"-framework MetalKit"
	"-framework QuartzCore"
	"-framework UIKit"
	"-framework UniformTypeIdentifiers"
)
# Only the Objective-C classes are visible to the app, so its own copies of zlib, FFmpeg and so on can't clash.
target_link_options(PPSSPPKit PRIVATE
	"LINKER:-exported_symbols_list,${CMAKE_CURRENT_SOURCE_DIR}/Resources/PPSSPPKit.exp"
	"LINKER:-dead_strip"
)

set_target_properties(PPSSPPKit PROPERTIES
	FRAMEWORK TRUE
	FRAMEWORK_VERSION A
	MACOSX_FRAMEWORK_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Info.plist.in"
	MACOSX_FRAMEWORK_IDENTIFIER "${PPSSPPKIT_BUNDLE_ID}"
	MACOSX_FRAMEWORK_BUNDLE_VERSION 1
	MACOSX_FRAMEWORK_SHORT_VERSION_STRING 1.0
	PUBLIC_HEADER "${publicHeaders}"
	RESOURCE "${resources}"
	XCODE_ATTRIBUTE_LD_DYLIB_INSTALL_NAME "@rpath/PPSSPPKit.framework/PPSSPPKit"
	XCODE_ATTRIBUTE_INSTALL_PATH "$(LOCAL_LIBRARY_DIR)/Frameworks"
	XCODE_GENERATE_SCHEME YES
	XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "${PPSSPPKIT_BUNDLE_ID}"
	XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"
	XCODE_ATTRIBUTE_DEFINES_MODULE YES
	XCODE_ATTRIBUTE_APPLICATION_EXTENSION_API_ONLY NO
	XCODE_ATTRIBUTE_DEBUG_INFORMATION_FORMAT "dwarf-with-dsym"
	# CMake pins products to its own build folder. The app looks for them in the one it shares with the
	# projects embedded in it.
	XCODE_ATTRIBUTE_CONFIGURATION_BUILD_DIR "$(BUILD_DIR)/$(CONFIGURATION)$(EFFECTIVE_PLATFORM_NAME)"
)
