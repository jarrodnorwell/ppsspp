# Run by PPSSPP's Core/CMakeLists.txt on each build, in place of the file with this name in PPSSPP's root:
# this folder is the CMake root here. Writes git-version.cpp, only when the version has changed.

get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/ext" REALPATH)
get_filename_component(root "${root}" DIRECTORY)
set(version "PPSSPPKit")
if(EXISTS "${root}/.git")
	find_package(Git QUIET)
	if(GIT_FOUND)
		execute_process(COMMAND "${GIT_EXECUTABLE}" describe --always WORKING_DIRECTORY "${root}"
			OUTPUT_VARIABLE described OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
		if(described)
			set(version "${described}")
		endif()
	endif()
endif()

set(code "// This is a generated file.\n\nconst char *PPSSPP_GIT_VERSION = \"${version}\";\n")
set(old "")
if(EXISTS "${OUTPUT_DIR}/git-version.cpp")
	file(READ "${OUTPUT_DIR}/git-version.cpp" old)
endif()
if(NOT code STREQUAL old)
	file(WRITE "${OUTPUT_DIR}/git-version.cpp" "${code}")
endif()
