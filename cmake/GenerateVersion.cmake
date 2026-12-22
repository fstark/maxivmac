# GenerateVersion.cmake — run at build time to stamp the version into a
# generated source file and the macOS Info.plist.
#
# The version is `git describe --tags --match "v*"`: "v0.1.0-alpha.1" on a
# tagged commit, "v0.1.0-alpha.1-3-gabc1234" after it, "dev-abc1234" before
# the first tag.  VERSION_OVERRIDE (CMake's MAXIVMAC_VERSION) replaces it.

execute_process(
    COMMAND git describe --tags --match "v*" --always
    WORKING_DIRECTORY "${SOURCE_DIR}"
    OUTPUT_VARIABLE GIT_VERSION
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE GIT_RESULT
)
if(VERSION_OVERRIDE)
    set(GIT_VERSION "${VERSION_OVERRIDE}")
elseif(NOT GIT_RESULT EQUAL 0 OR GIT_VERSION STREQUAL "")
    set(GIT_VERSION "dev-unknown")
elseif(NOT GIT_VERSION MATCHES "^v")
    set(GIT_VERSION "dev-${GIT_VERSION}")
endif()

configure_file("${SOURCE_DIR}/src/platform/version.cpp.in"
               "${BINARY_DIR}/generated/version.cpp" @ONLY)

# Info.plist: macOS wants numbers for the displayed version
# ("0.1.0" from "v0.1.0-alpha.1-3-gabc1234"); the build number is the
# full version string.
if(GIT_VERSION MATCHES "^v?([0-9]+\\.[0-9]+(\\.[0-9]+)?)")
    set(SHORT_VERSION "${CMAKE_MATCH_1}")
else()
    set(SHORT_VERSION "0.0.0")
endif()
set(BUNDLE_VERSION "${GIT_VERSION}")
configure_file("${SOURCE_DIR}/cmake/Info.plist.in"
               "${BINARY_DIR}/Info.plist" @ONLY)
