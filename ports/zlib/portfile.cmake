# The Chromium fork of zlib - which is the zlib Node.js ships.
#
# Why this port exists instead of using the registry's zlib: the registry builds madler 1.3.2,
# which is different source, has no SIMD crc32/adler32, and is missing the inflate/deflate
# corrections Chromium and oss-fuzz produced and upstream never merged. Node.js's behaviour -
# its compression paths, the official suite's zlib cases, `process.versions.zlib` - is the
# reference this repository is held to, so the library has to be the one Node.js vendors.
# The reasoning and the accepted blast radius (248 registry ports depend on zlib) are recorded
# in docs/decisions/.
#
# The rest of the file is derived from the zlib port of the pinned vcpkg baseline, so that the
# conventions vcpkg expects - static/dynamic layout, debug suffixes, pkg-config, the exported
# CMake config - stay exactly what consumers already get.
#
# Source: the commit Node.js v26.15.0 vendors, `1.4-02826db` in its own update message. The
# tree calls itself 1.4; from 1.4 on it no longer appends the '-motley' suffix, so the version
# string alone no longer says "this is the fork". The assertion further down checks both that
# the built tree reports the manifest's version and that two files only Chromium's tree carries
# are present. Chromium drives this tree from GN, so the CMakeLists in it is a second-class
# path; that is why the patch set below is needed at all.
#
# The URL is Gitiles' view of the directory as a repository: its commits hold only
# third_party/zlib and their SHAs are not the ones chromium/src uses (the previous pin,
# 456ae730, was such a commit too). Fetching a chromium/src SHA from it fails with "want ...
# not valid" (measured 2026-12-11), so the pin has to be a commit from this view - 02826db is
# the one Node's own update names, and its tree matches node's deps/zlib on every file except
# node's zconf.h edit, which patch 0004 covers.
vcpkg_from_git(
    OUT_SOURCE_PATH SOURCE_PATH
    URL https://chromium.googlesource.com/chromium/src/third_party/zlib
    REF 02826dbec8efeccfcd8960142c75fd704f0ddd03
    PATCHES
        0001-no-version-script-on-ohos.patch
        0002-do-not-build-the-benchmark-unless-testing.patch
        0003-simd-settings-node-uses.patch
        0004-plain-system-zlib-names.patch
        0005-arm64-windows-msvc.patch
        0006-msvc-static-archive-name.patch
        0007-shared-target-resource.patch
        0008-msvc-shared-output-name.patch
)

# 1.4's CMake path reads win32/zlib.def unconditionally (CMakeLists.txt:198), but Chromium
# removed the file from the tree - its own build is GN, which does not use it. Node's tree keeps
# it for its gyp build, so the file restored here is node's own copy: without it the configure
# fails on every platform, and with it the Windows DLL gets the export list Node's build uses.
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/win32-zlib.def"
    DESTINATION "${SOURCE_PATH}/win32" RENAME zlib.def)

string(COMPARE EQUAL "${VCPKG_LIBRARY_LINKAGE}" "dynamic" ZLIB_BUILD_SHARED)
string(COMPARE EQUAL "${VCPKG_LIBRARY_LINKAGE}" "static" ZLIB_BUILD_STATIC)

# ENABLE_SIMD_OPTIMIZATIONS defaults to OFF in the fork's CMakeLists, so leaving it alone would
# produce the one thing this port exists to avoid: a zlib without the CPU-dispatch code Node.js
# runs. Patch 0003 makes the enabled path use Node.js's define set rather than Chromium's - in
# particular it leaves the crc32 SIMD off, because Node.js leaves it off. Patch 0005 does the
# same for the ARM64 branch, which upstream only recognises under the POSIX spellings of the
# architecture: on Windows CMake calls it ARM64, so a Windows ARM64 build used to receive no
# SIMD defines at all and died inside the fork. It also carries the one source change MSVC needs:
# adler32_simd.c initialises its NEON vectors from brace lists, which clang and gcc allow and
# MSVC's own vector types do not.
vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DZLIB_BUILD_TESTING=OFF
        -DZLIB_BUILD_SHARED=${ZLIB_BUILD_SHARED}
        -DZLIB_BUILD_STATIC=${ZLIB_BUILD_STATIC}
        -DENABLE_SIMD_OPTIMIZATIONS=ON
)

vcpkg_cmake_install()
vcpkg_copy_pdbs()
vcpkg_cmake_config_fixup(CONFIG_PATH "lib/cmake/zlib")
vcpkg_fixup_pkgconfig()

if(VCPKG_TARGET_IS_WINDOWS AND VCPKG_LIBRARY_LINKAGE STREQUAL "static")
    vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/lib/pkgconfig/zlib.pc" " -lz" " -lzs")
endif()
if(NOT VCPKG_BUILD_TYPE)
    vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/debug/lib/pkgconfig/zlib.pc" "/include" "/../include")
    if(VCPKG_TARGET_IS_WINDOWS)
        if(VCPKG_LIBRARY_LINKAGE STREQUAL "static")
            vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/debug/lib/pkgconfig/zlib.pc" " -lz" " -lzsd")
        else()
            vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/debug/lib/pkgconfig/zlib.pc" " -lz" " -lzd")
        endif()
    endif()
endif()

if(VCPKG_LIBRARY_LINKAGE STREQUAL "static")
    vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/include/zconf.h" "ifdef ZLIB_DLL" "if 0")
    vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/share/zlib/ZLIBConfig.cmake" [[_ZLIB_supported_components "shared" "static"]] [[_ZLIB_supported_components "static"]])
else()
    vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/include/zconf.h" "ifdef ZLIB_DLL" "if 1")
    vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/share/zlib/ZLIBConfig.cmake" [[_ZLIB_supported_components "shared" "static"]] [[_ZLIB_supported_components "shared"]])
endif()

# 1.4's config, asked without COMPONENTS, includes every supported component and then requires
# both ZLIB::ZLIB (shared) and ZLIB::ZLIBSTATIC (static) to exist. A vcpkg triplet builds one
# linkage, so the package that is installed is reported as missing - measured on the first
# 26.15.0 matrix run, where every leg died in the node config's find_dependency(ZLIB). Only that
# verdict is undone here: an unsupported or absent component still fails, because neither case
# creates a target. Consumers normalize the target name themselves (the test project and the
# node port's exported config both do).
file(APPEND "${CURRENT_PACKAGES_DIR}/share/zlib/ZLIBConfig.cmake" [[

# --- one linkage per triplet, added by the vcpkg port -------------------------------------
if((TARGET ZLIB::ZLIB OR TARGET ZLIB::ZLIBSTATIC)
   AND NOT ZLIB_FOUND
   AND ZLIB_NOT_FOUND_MESSAGE MATCHES "not created")
    set(ZLIB_FOUND TRUE)
    unset(ZLIB_NOT_FOUND_MESSAGE)
endif()
# --- end -----------------------------------------------------------------------------------
]])

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")
file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/share")

file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/vcpkg-cmake-wrapper.cmake" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
file(COPY "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")

# ---------------------------------------------------------------------------
# The fork must be the fork.
#
# A port whose source silently drifts back to something else is worse than the wrong library,
# because nothing in the build output says so. The version string inside zlib.h is the one the
# runtime reports through `zlibVersion()`, so it is the honest thing to assert, and it has to
# equal the manifest's version. That equality is no longer enough on its own: from 1.4 the fork
# stopped adding the '-motley' suffix, so the string reads the same as madler's 1.4. Two files
# that only Chromium's tree carries answer the second half - chromeconf.h (the symbol-prefix
# config) and the SIMD inflate chunk copy under contrib/optimizations/.
# ---------------------------------------------------------------------------
file(READ "${CURRENT_PACKAGES_DIR}/include/zlib.h" _zlib_h)
string(REGEX MATCH "#define ZLIB_VERSION \"([^\"]+)\"" _match "${_zlib_h}")
if(NOT _match)
    message(FATAL_ERROR "zlib port: no ZLIB_VERSION in the installed zlib.h")
endif()
set(_zlib_version "${CMAKE_MATCH_1}")
if(NOT _zlib_version STREQUAL "${VERSION}")
    message(FATAL_ERROR
        "zlib port: installed zlib.h reports version '${_zlib_version}', not the pinned "
        "'${VERSION}'. Either the source moved off the pinned commit or the wrong portfile "
        "built it; a consumer would get a zlib while believing it got the fork.")
endif()
foreach(_marker chromeconf.h contrib/optimizations/inflate.c)
    if(NOT EXISTS "${SOURCE_PATH}/${_marker}")
        message(FATAL_ERROR
            "zlib port: the source tree is not Chromium's fork - '${_marker}' is missing. The "
            "pinned commit is a directory of chromium/src, and madler's zlib has no such file.")
    endif()
endforeach()
unset(_marker)
unset(_zlib_h)
message(STATUS "zlib port: built the fork, ZLIB_VERSION '${_zlib_version}'")
