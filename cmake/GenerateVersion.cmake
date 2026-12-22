# GenerateVersion.cmake — run at build time to stamp the git version
# into a generated source file.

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
