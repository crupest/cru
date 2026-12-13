# spellchecker: ignore RELWITHDEBINFO fsanitize

cmake_minimum_required(VERSION 3.21)

set(_cru_is_top_level_project OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
	set(_cru_is_top_level_project ON)
endif()

if(_cru_is_top_level_project)
	set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL "Generate compile_commands.json")
endif()

# Only use vcpkg when all conditions below are met:
# 1. On Windows. For other platforms, we use the ones from system package manager.
# 2. cru is the top level project. Because toolchain setting does not work for
# subprojects. And in such case, the top level project should set the toolchain
# file for vcpkg.
# 3. No other toolchain file is set by the user.
if(WIN32 AND _cru_is_top_level_project)
	set(CRU_VCPKG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg" CACHE PATH "Path to vcpkg root directory")
	set(CRU_VCPKG_TOOLCHAIN_FILE "${CRU_VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake")
	if(DEFINED CMAKE_TOOLCHAIN_FILE AND NOT "${CMAKE_TOOLCHAIN_FILE}" STREQUAL "${CRU_VCPKG_TOOLCHAIN_FILE}")
		message(STATUS "Using user-defined CMAKE_TOOLCHAIN_FILE: ${CMAKE_TOOLCHAIN_FILE}. vcpkg setup skipped.")
	elseif(NOT EXISTS "${CRU_VCPKG_TOOLCHAIN_FILE}")
		message(WARNING "vcpkg toolchain file not found at ${CRU_VCPKG_TOOLCHAIN_FILE}. "
			"Please set CRU_VCPKG_ROOT to the correct path. "
			"Otherwise, necessary dependencies may not be found.")
	else()
		set(CMAKE_TOOLCHAIN_FILE "${CRU_VCPKG_TOOLCHAIN_FILE}" CACHE STRING "Vcpkg toolchain file")
		message(STATUS "Using vcpkg toolchain file: ${CRU_VCPKG_TOOLCHAIN_FILE}")
	endif()
endif()

project(cru)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/output/$<CONFIG>)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/output/$<CONFIG>)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/output/$<CONFIG>)

option(CRU_ASAN "Build this target with AddressSanitizer" OFF)
option(CRU_BUILD_CAIRO_ON_WINDOWS "Build cairo graphics target on Windows" OFF)
option(CRU_MSVC_RELWITHDEBINFO_USE_OB2 "Use /Ob2 for RelWithDebInfo on MSVC" ${PROJECT_IS_TOP_LEVEL})

if(CRU_MSVC_RELWITHDEBINFO_USE_OB2 AND MSVC)
	# CMake defaults RelWithDebInfo to /Ob1, which leaves the small helpers in
	# <atomic> and similar headers out of line. That roughly doubles the cost of
	# hot paths such as the RCU read path, so inline like Release does while
	# keeping the debug info. Replace the flag instead of appending one, which
	# would make every compile emit D9025.
	string(REPLACE "/Ob1" "/Ob2" CMAKE_CXX_FLAGS_RELWITHDEBINFO
		"${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
endif()


if(CRU_ASAN)
	if(MSVC)
		string(APPEND CMAKE_C_FLAGS " /fsanitize=address")
		string(APPEND CMAKE_CXX_FLAGS " /fsanitize=address")
	else()
		string(APPEND CMAKE_C_FLAGS " -fsanitize=address")
		string(APPEND CMAKE_CXX_FLAGS " -fsanitize=address")
		string(APPEND CMAKE_EXE_LINKER_FLAGS " -fsanitize=address")
		string(APPEND CMAKE_SHARED_LINKER_FLAGS " -fsanitize=address")
		string(APPEND CMAKE_MODULE_LINKER_FLAGS " -fsanitize=address")
	endif()
endif()

# TODO: Logic for being subproject.
if (APPLE)
	set(CRU_HOMEBREW_PREFIX "" CACHE PATH "Homebrew prefix for macOS dependencies")
	if (NOT CRU_HOMEBREW_PREFIX)
		execute_process(
			COMMAND brew --prefix
			RESULT_VARIABLE _cru_brew_prefix_result
			OUTPUT_VARIABLE _cru_brew_prefix
			OUTPUT_STRIP_TRAILING_WHITESPACE
			ERROR_QUIET
		)

		if (_cru_brew_prefix_result EQUAL 0 AND _cru_brew_prefix)
			set(CRU_HOMEBREW_PREFIX "${_cru_brew_prefix}" CACHE PATH "Homebrew prefix for macOS dependencies" FORCE)
		else()
			message(FATAL_ERROR
				"Failed to detect Homebrew prefix with 'brew --prefix'.\n"
				"Homebrew-provided dependencies are required on macOS.\n"
				"Please install Homebrew and required packages, or configure with -DCRU_HOMEBREW_PREFIX=<brew-prefix>."
			)
		endif()
	endif()

	if (NOT EXISTS "${CRU_HOMEBREW_PREFIX}")
		message(FATAL_ERROR "CRU_HOMEBREW_PREFIX does not exist: ${CRU_HOMEBREW_PREFIX}")
	endif()

	list(PREPEND CMAKE_SYSTEM_PREFIX_PATH "${CRU_HOMEBREW_PREFIX}")
endif()

add_subdirectory(lib/Catch2)

enable_testing()

if (MSVC)
	add_compile_options(/utf-8)
endif()

set(CRU_INCLUDE_DIR ${PROJECT_SOURCE_DIR}/include)
set(CRU_ASSETS_DIR ${PROJECT_SOURCE_DIR}/assets)

function(target_add_resources target res_dir)
	message("Add resources files in ${res_dir} to target ${target}.")

	file(GLOB_RECURSE RES_SOURCES "${CRU_ASSETS_DIR}/${res_dir}/*")
	target_sources(${target} PUBLIC ${RES_SOURCES})
	foreach (RES_FILE ${RES_SOURCES})
		file(RELATIVE_PATH RES_PATH ${CRU_ASSETS_DIR} ${RES_FILE})
		cmake_path(GET RES_PATH PARENT_PATH RES_PATH)
		set_property(SOURCE ${RES_FILE} PROPERTY MACOSX_PACKAGE_LOCATION "Resources/${RES_PATH}")
	endforeach(RES_FILE)
endfunction()

add_subdirectory(src)
add_subdirectory(test)
add_subdirectory(demos)

if(EMSCRIPTEN)
	execute_process(COMMAND ${CMAKE_C_COMPILER} --cflags OUTPUT_VARIABLE CLANGD_FLAGS_TO_ADD)
	separate_arguments(CLANGD_FLAGS_TO_ADD UNIX_COMMAND "${CLANGD_FLAGS_TO_ADD}")
	list(JOIN CLANGD_FLAGS_TO_ADD ", " CLANGD_FLAGS_TO_ADD)
endif()

configure_file("${PROJECT_SOURCE_DIR}/scripts/clangd.in" "${PROJECT_BINARY_DIR}/clangd")

function(cru_process_dir dir)
	get_property(targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
	foreach(target ${targets})
		get_property(target_type TARGET "${target}" PROPERTY TYPE)
		if(NOT "${target_type}" MATCHES "^(EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY)$")
			continue()
		endif()

		if(WIN32)
			if("${target_type}" STREQUAL "SHARED_LIBRARY")
				target_compile_definitions("${target}" PRIVATE CRU_IS_DLL=1)
			endif()
		endif()
	endforeach()
	get_property(subdirectories DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
	foreach(subdir ${subdirectories})
		cru_process_dir("${subdir}")
	endforeach()
endfunction()

cru_process_dir(".")
