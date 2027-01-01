cmake_minimum_required(VERSION 3.20)

# The version comes from git tags (v0.1.0-alpha.1, ...), see
# cmake/GenerateVersion.cmake; MAXIVMAC_VERSION overrides it.
project(maxivmac LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# C++23
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# Version from git (generated at build time)
# ---------------------------------------------------------------------------
# MAXIVMAC_VERSION overrides git describe (e.g. for package builds without .git)
set(MAXIVMAC_VERSION "" CACHE STRING "Version string (default: from git describe)")
set(VERSION_GENERATED "${CMAKE_BINARY_DIR}/generated/version.cpp")
set(INFO_PLIST_GENERATED "${CMAKE_BINARY_DIR}/Info.plist")
# Oldest macOS the app runs on, for Info.plist.  Homebrew sets a deployment
# target; without one, use this Mac's major version.
set(MACOS_MINIMUM "${CMAKE_OSX_DEPLOYMENT_TARGET}")
if(APPLE AND MACOS_MINIMUM STREQUAL "")
    execute_process(COMMAND sw_vers -productVersion
        OUTPUT_VARIABLE MACOS_MINIMUM OUTPUT_STRIP_TRAILING_WHITESPACE)
    string(REGEX REPLACE "\\..*" ".0" MACOS_MINIMUM "${MACOS_MINIMUM}")
endif()
add_custom_target(generate_version ALL
    COMMAND ${CMAKE_COMMAND}
        -DSOURCE_DIR=${CMAKE_SOURCE_DIR}
        -DBINARY_DIR=${CMAKE_BINARY_DIR}
        -DVERSION_OVERRIDE=${MAXIVMAC_VERSION}
        -DMACOS_MINIMUM=${MACOS_MINIMUM}
        -P ${CMAKE_SOURCE_DIR}/cmake/GenerateVersion.cmake
    BYPRODUCTS "${VERSION_GENERATED}" "${INFO_PLIST_GENERATED}"
        "${CMAKE_BINARY_DIR}/Info-Macintosh.plist"
    COMMENT "Stamping git version"
)
# Ensure file exists for first configure (before first build)
if(NOT EXISTS "${VERSION_GENERATED}")
    execute_process(
        COMMAND ${CMAKE_COMMAND}
            -DSOURCE_DIR=${CMAKE_SOURCE_DIR}
            -DBINARY_DIR=${CMAKE_BINARY_DIR}
            -DVERSION_OVERRIDE=${MAXIVMAC_VERSION}
            -DMACOS_MINIMUM=${MACOS_MINIMUM}
            -P ${CMAKE_SOURCE_DIR}/cmake/GenerateVersion.cmake
    )
endif()

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------

# Debug
set(MINIVMAC_ABNORMAL_REPORTS "0" CACHE STRING "Enable abnormal reports (1/0)")

# ---------------------------------------------------------------------------
# Source files
# ---------------------------------------------------------------------------
set(MINIVMAC_SOURCES
    # Core
    src/core/machine_config.cpp
    src/core/model_defs.cpp
    src/core/config_loader.cpp
    src/core/memory_size.cpp
    src/core/monitor_sizes.cpp
    src/core/saved_pram.cpp
    src/core/speed.cpp
    src/config/mac_file.cpp
    src/config/mac_file_write.cpp
    src/config/machine_folder.cpp
    src/config/pram_file.cpp
    src/launcher/machine_picture.cpp
    src/launcher/learned_systems.cpp
    src/launcher/snapshots.cpp
    src/launcher/state_file.cpp
    src/launcher/picture_raster.cpp
    src/launcher/entry_picture.cpp
    src/launcher/machine_text.cpp
    src/launcher/machine_edit.cpp
    src/launcher/battery.cpp
    src/launcher/tips.cpp
    src/storage/image_kind.cpp
    src/launcher/machine_lock.cpp
    src/launcher/running_macs.cpp
    src/launcher/keep_template.cpp
    src/core/wire_bus.cpp
    src/core/ict_scheduler.cpp
    src/core/rig.cpp
    src/core/machine.cpp
    src/core/extn_clip.cpp
    src/core/pict_convert.cpp
    src/core/extn_clip_pict.cpp
    src/core/extn_extfs.cpp
    src/core/extn_system.cpp
    src/core/extfs_log.cpp
    src/core/diag.cpp
    src/core/state_recorder.cpp

    # Utility
    src/util/macroman.cpp
    src/util/exe_path.cpp
    src/util/wav_writer.cpp
    src/util/time_limit.cpp
    src/util/stop_signal.cpp

    # Storage
    src/storage/host_file.cpp
    src/storage/cow_header.cpp
    src/storage/cow_file.cpp
    src/storage/disk_copy.cpp
    src/storage/appledouble.cpp
    src/storage/atomic_file.cpp
    src/storage/filename_encoding.cpp
    src/storage/text_convert.cpp
    src/storage/host_volume.cpp
    src/storage/drive_manager.cpp
    src/storage/icon_builder.cpp

    # Language / type system
    src/lang/type_registry.cpp
    src/lang/global_registry.cpp

    # CPU
    src/cpu/m68k_tables.cpp
    src/cpu/mmu_68030.cpp
    src/cpu/packed_decimal.cpp
    src/cpu/m68k.cpp
    src/cpu/trap_counter.cpp
    src/cpu/trap_defs.cpp
    src/cpu/trap_tracer.cpp
    src/cpu/cpu.cpp
    src/cpu/disasm.cpp

    # Debugger
    src/debugger/debugger.cpp
    src/debugger/dbg_io.cpp
    src/debugger/dbg_client.cpp
    src/debugger/cmd_parser.cpp
    src/debugger/cmd_util.cpp
    src/debugger/cmd_exec.cpp
    src/debugger/cmd_break.cpp
    src/debugger/cmd_memory.cpp
    src/debugger/cmd_trace.cpp
    src/debugger/cmd_diag.cpp
    src/debugger/cmd_info.cpp
    src/debugger/cmd_help.cpp
    src/debugger/cmd_cd.cpp
    src/debugger/cmd_disk.cpp
    src/debugger/cmd_drive.cpp
    src/debugger/cmd_clipboard.cpp
    src/debugger/cmd_screen.cpp
    src/debugger/checkpoint.cpp
    src/debugger/cmd_checkpoint.cpp
    src/debugger/cmd_guest.cpp
    src/debugger/symbols.cpp
    src/debugger/expr.cpp
    src/debugger/bp_text.cpp
    src/debugger/bp_power.cpp
    src/debugger/bp_screen.cpp
    src/debugger/cmd_script.cpp
    src/debugger/script_keymap.cpp
    src/debugger/settings.cpp
    src/debugger/duration.cpp

    # Guest memory introspection
    src/guest/guest_dialog.cpp
    src/guest/flush_volumes.cpp
    src/guest/guest_mem.cpp
    src/guest/guest_screen.cpp

    # Devices
    src/devices/device.cpp
    src/devices/via_base.cpp
    src/devices/via.cpp
    src/devices/via2.cpp
    src/devices/iwm.cpp
    src/devices/scc.cpp
    src/devices/serial_factory.cpp
    src/devices/rtc.cpp
    src/devices/rom.cpp
    src/devices/rom_sums.cpp
    src/devices/scsi.cpp
    src/devices/scsi_block_device.cpp
    src/devices/scsi_cdrom.cpp
    src/devices/scsi_daynaport.cpp
    src/devices/scsi_disk.cpp
    src/devices/ncr5380.cpp
    src/devices/sony.cpp
    src/devices/ethernet.cpp
    src/devices/network.cpp
    src/devices/serial_slirp.cpp
    src/devices/slirp_net.cpp
    src/devices/disk_cost.cpp
    src/devices/port_forward.cpp
    src/devices/screen.cpp
    src/devices/video.cpp
    src/devices/mouse.cpp
    src/devices/adb.cpp
    src/devices/asc.cpp
    src/devices/sound.cpp
    src/devices/keyboard.cpp
    src/devices/pmu.cpp
    src/devices/egret.cpp
    src/devices/v8.cpp
    src/devices/v8_sound.cpp

    # Platform — common
    src/core/main.cpp
    src/platform/common/osglu_common.cpp
    src/platform/common/event_queue.cpp
    src/platform/common/param_buffers.cpp
    src/platform/common/keyboard_map.cpp
    src/platform/common/path_utils.cpp
    src/platform/common/dbglog_platform.cpp
    src/platform/common/tick_timer.cpp
    src/platform/common/disk_image.cpp
    src/platform/common/disk_io.cpp
    src/platform/common/cd_drives.cpp
    src/platform/common/disk_box.cpp
    src/platform/common/disk_notices.cpp
    src/platform/common/mac_disk_box.cpp
    src/guest/asked_disk.cpp
    src/core/floppy_drives.cpp
    src/platform/common/scsi_disks.cpp
    src/platform/common/rom_loader.cpp
    src/platform/screen_convert.cpp
    src/platform/emulator_shell.cpp

    # Platform — SDL (windowing, audio, keyboard)
    src/platform/sdl_sound.cpp
    src/platform/sdl_keyboard.cpp

    # Platform — ImGui backend
    src/platform/imgui_backend.cpp
    src/platform/crt_effect.cpp
    src/platform/gl_texture.cpp
    src/platform/launcher_view.cpp
    src/platform/desk_icons.cpp
    src/platform/machine_panel.cpp
    src/platform/running_panel.cpp
    src/platform/disk_drawer.cpp
    src/platform/toast.cpp
    src/platform/disk_pictures.cpp
    src/platform/machine_panel_popups.cpp
    src/platform/file_dialog.cpp
    src/platform/machine_textures.cpp
    src/platform/desk_ui.cpp
    src/platform/desk_window.cpp
    src/platform/window_icon.cpp
    src/platform/ui_script.cpp
    src/platform/launcher_app.cpp
    src/platform/imgui_overlay.cpp
    src/platform/lomem_globals.cpp
    src/platform/host_pasteboard.cpp
    src/platform/system_clipboard.cpp
    src/platform/stb_impl.cpp
    src/platform/host_shell.cpp

    # Platform — Headless backend
    src/platform/headless_backend.cpp

    # Unified entry point
    src/platform/app_main.cpp
)

add_executable(maxivmac ${MINIVMAC_SOURCES})

# The templates of the launcher, and the disks that they share, from extras/disks (also listed
# in .gitattributes).  A development build finds them beside the executable.
set(MAXIVMAC_TEMPLATE_DISKS 1.1.dsk 2.0.dsk 3.2.dsk 6.0.8.hfs 6.0.8-color.hfs 7.1.hfs)
file(GLOB MAXIVMAC_TEMPLATE_FILES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/dist/templates/*/*")
# Changes when a template is renamed or removed, which leaves the dates of the others alone
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/templates.txt" CONTENT "${MAXIVMAC_TEMPLATE_FILES}")
add_custom_command(
    OUTPUT "${CMAKE_BINARY_DIR}/templates.stamp"
    COMMAND ${CMAKE_COMMAND} "-DSOURCE=${CMAKE_SOURCE_DIR}" "-DDEST=${CMAKE_BINARY_DIR}/templates"
        "-DDISKS=${MAXIVMAC_TEMPLATE_DISKS}" -P "${CMAKE_SOURCE_DIR}/cmake/MakeTemplates.cmake"
    COMMAND ${CMAKE_COMMAND} -E touch "${CMAKE_BINARY_DIR}/templates.stamp"
    DEPENDS ${MAXIVMAC_TEMPLATE_FILES} "${CMAKE_BINARY_DIR}/templates.txt"
        "${CMAKE_SOURCE_DIR}/cmake/MakeTemplates.cmake"
    COMMENT "Templates"
    VERBATIM
)
add_custom_target(templates ALL DEPENDS "${CMAKE_BINARY_DIR}/templates.stamp")

# macOS pasteboard change counter (Objective-C++)
if(APPLE)
    target_sources(maxivmac PRIVATE src/platform/platform_macos.mm)
    target_link_libraries(maxivmac PRIVATE "-framework AppKit" "-framework UniformTypeIdentifiers")
endif()

# ---------------------------------------------------------------------------
# SDL3 (always required — headless mode uses null stubs at runtime)
# ---------------------------------------------------------------------------
find_package(SDL3 REQUIRED)
message(STATUS "Found SDL3")
target_link_libraries(maxivmac PRIVATE SDL3::SDL3)

# ---------------------------------------------------------------------------
# ImGui
# ---------------------------------------------------------------------------
set(IMGUI_DIR "${CMAKE_SOURCE_DIR}/libs/imgui")
if(NOT EXISTS "${IMGUI_DIR}/imgui.h")
    message(FATAL_ERROR "ImGui not found at ${IMGUI_DIR}. "
        "Please vendor Dear ImGui into libs/imgui/.")
endif()
set(IMGUI_SOURCES
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/imgui_demo.cpp
    ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)
target_sources(maxivmac PRIVATE ${IMGUI_SOURCES})
target_include_directories(maxivmac PRIVATE
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
)
find_package(OpenGL REQUIRED)
target_link_libraries(maxivmac PRIVATE OpenGL::GL)

# On Linux, we may need X11
if(UNIX AND NOT APPLE)
    find_package(X11)
    if(X11_FOUND)
        target_link_libraries(maxivmac PRIVATE X11::X11)
    endif()
endif()

# On Windows, link winsock etc. if needed
if(WIN32)
    target_link_libraries(maxivmac PRIVATE winmm)
endif()

# ---------------------------------------------------------------------------
# Common settings
# ---------------------------------------------------------------------------

# Include paths: src/ for source headers.
target_include_directories(maxivmac PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/stb"
    "${CMAKE_BINARY_DIR}/generated"
)
target_include_directories(maxivmac SYSTEM PRIVATE "${CMAKE_SOURCE_DIR}/libs") # nlohmann/json.hpp

# Build-time generated version source
target_sources(maxivmac PRIVATE "${VERSION_GENERATED}")
add_dependencies(maxivmac generate_version)

# Build-time definitions: optional feature toggles
target_compile_definitions(maxivmac PRIVATE
    "WantAbnormalReports=${MINIVMAC_ABNORMAL_REPORTS}"
    "HAVE_SDL=1"
)

# Compiler flags matching the original Xcode project
target_compile_options(maxivmac PRIVATE
    -Wall
    -Wextra
    -Werror
    -Wundef
    -Wno-write-strings
)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(maxivmac PRIVATE -Wconditional-uninitialized)
endif()
if(MINGW)
    target_compile_definitions(maxivmac PRIVATE __USE_MINGW_ANSI_STDIO=1)
endif()

# Third-party code: suppress warnings-as-errors
set_source_files_properties(src/platform/stb_impl.cpp PROPERTIES
    COMPILE_FLAGS "-Wno-error"
)
set_source_files_properties(${IMGUI_SOURCES} PROPERTIES
    COMPILE_FLAGS "-Wno-error"
)

# Optimization: Release uses -Os (optimize for size), matching the original
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_C_FLAGS_RELEASE "-Os -DNDEBUG" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_RELEASE "-Os -DNDEBUG" CACHE STRING "" FORCE)

# ---------------------------------------------------------------------------
# Code coverage (clang source-based)
# ---------------------------------------------------------------------------
option(MAXIVMAC_COVERAGE "Build with code coverage instrumentation" OFF)
if(MAXIVMAC_COVERAGE)
    target_compile_options(maxivmac PRIVATE
        -fprofile-instr-generate -fcoverage-mapping)
    target_link_options(maxivmac PRIVATE
        -fprofile-instr-generate -fcoverage-mapping)
endif()

# ---------------------------------------------------------------------------
# Sanitizers (ASan + UBSan)
# ---------------------------------------------------------------------------
option(MAXIVMAC_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
if(MAXIVMAC_SANITIZE)
    target_compile_options(maxivmac PRIVATE
        -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(maxivmac PRIVATE
        -fsanitize=address,undefined)
endif()

# ---------------------------------------------------------------------------
# Networking (auto-detected: uses libslirp when available)
# ---------------------------------------------------------------------------
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(SLIRP IMPORTED_TARGET slirp)
endif()
if(SLIRP_FOUND)
    target_link_libraries(maxivmac PRIVATE PkgConfig::SLIRP)
    target_compile_definitions(maxivmac PRIVATE "HAVE_SLIRP=1")
    message(STATUS "Networking: enabled (libslirp ${SLIRP_VERSION})")
else()
    target_compile_definitions(maxivmac PRIVATE "HAVE_SLIRP=0")
    message(STATUS "Networking: disabled (libslirp not found)")
endif()

# ---------------------------------------------------------------------------
# Icon extraction tool
# ---------------------------------------------------------------------------
add_executable(icon-extract
    tools/icon_extract/icon_extract.cpp
    tools/icon_extract/resource_fork.cpp
    tools/icon_extract/icon_decode.cpp
    tools/icon_extract/icns_decode.cpp
    tools/icon_extract/png_text.cpp
    tools/icon_extract/stb_impl.cpp
    src/storage/appledouble.cpp
    src/storage/atomic_file.cpp
    src/storage/filename_encoding.cpp
    src/storage/text_convert.cpp
    src/util/macroman.cpp
)
target_include_directories(icon-extract PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/tools/icon_extract"
    "${CMAKE_SOURCE_DIR}/libs/stb"
    "${CMAKE_SOURCE_DIR}/libs"
)
target_compile_options(icon-extract PRIVATE -Wall -Wextra -Werror)
set_source_files_properties(tools/icon_extract/stb_impl.cpp PROPERTIES
    COMPILE_FLAGS "-Wno-error"
)

# ---------------------------------------------------------------------------
# Machine picture contact sheet (launcher icons review)
# ---------------------------------------------------------------------------
add_executable(machine-pictures
    tools/machine_pictures/machine_pictures.cpp
    src/launcher/machine_picture.cpp
)
target_include_directories(machine-pictures PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_compile_options(machine-pictures PRIVATE -Wall -Wextra -Werror)

# ---------------------------------------------------------------------------
# AppleDouble → MacBinary converter
# ---------------------------------------------------------------------------
add_executable(ad2bin
    tools/ad2bin/ad2bin.cpp
    src/storage/appledouble.cpp
    src/storage/atomic_file.cpp
    src/storage/filename_encoding.cpp
    src/storage/text_convert.cpp
    src/util/macroman.cpp
)
target_include_directories(ad2bin PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_compile_options(ad2bin PRIVATE -Wall -Wextra -Werror)

# ---------------------------------------------------------------------------
# Disk image utility
# ---------------------------------------------------------------------------
add_custom_command(
    OUTPUT "${CMAKE_BINARY_DIR}/driver43_data.h"
    COMMAND ${CMAKE_COMMAND}
        -DIN=${CMAKE_SOURCE_DIR}/tools/imgutil/driver43.bin
        -DOUT=${CMAKE_BINARY_DIR}/driver43_data.h
        -P ${CMAKE_SOURCE_DIR}/cmake/embed_driver.cmake
    DEPENDS "${CMAKE_SOURCE_DIR}/tools/imgutil/driver43.bin"
            "${CMAKE_SOURCE_DIR}/cmake/embed_driver.cmake"
    COMMENT "Embedding driver43.bin"
)
add_executable(imgutil
    tools/imgutil/imgutil.cpp
    "${CMAKE_BINARY_DIR}/driver43_data.h"
)
target_include_directories(imgutil PRIVATE "${CMAKE_BINARY_DIR}")
target_compile_options(imgutil PRIVATE -Wall -Wextra -Werror)

# ---------------------------------------------------------------------------
# Unit tests
# ---------------------------------------------------------------------------
enable_testing()
add_executable(tests
    test/test_main.cpp
    test/test_slip.cpp
    test/test_tracing.cpp
    test/test_debugger.cpp
    test/test_appledouble.cpp
    test/test_host_volume.cpp
    test/test_host_file.cpp
    test/test_cow_file.cpp
    test/test_disk_copy.cpp
    test/test_disk_io.cpp
    src/platform/common/disk_image.cpp
    src/platform/common/disk_io.cpp
    src/platform/common/disk_box.cpp
    src/platform/common/disk_notices.cpp
    test/test_disk_box.cpp
    src/core/floppy_drives.cpp
    src/storage/host_file.cpp
    src/storage/cow_header.cpp
    src/storage/cow_file.cpp
    src/storage/disk_copy.cpp
    test/test_extfs.cpp
    src/core/extn_extfs.cpp
    test/test_stubs.cpp
    test/test_resource_fork.cpp
    test/test_event_queue.cpp
    src/platform/common/event_queue.cpp
    src/cpu/trap_defs.cpp
    src/cpu/trap_tracer.cpp
    src/cpu/trap_counter.cpp
    src/platform/lomem_globals.cpp
    src/debugger/symbols.cpp
    src/debugger/expr.cpp
    src/debugger/cmd_parser.cpp
    src/debugger/dbg_io.cpp
    src/debugger/settings.cpp
    src/debugger/duration.cpp
    src/storage/appledouble.cpp
    src/storage/atomic_file.cpp
    src/storage/filename_encoding.cpp
    src/storage/text_convert.cpp
    src/storage/host_volume.cpp
    src/storage/drive_manager.cpp
    src/storage/icon_builder.cpp
    src/core/diag.cpp
    src/lang/type_registry.cpp
    src/lang/global_registry.cpp
    src/util/macroman.cpp
    tools/icon_extract/resource_fork.cpp
    tools/icon_extract/icon_decode.cpp
    test/test_drive_manager.cpp
    test/test_types.cpp
    test/test_ui.cpp
    test/test_model_defs.cpp
    test/test_screen_convert.cpp
    src/platform/screen_convert.cpp
    test/test_mac_file.cpp
    test/test_mac_file_write.cpp
    test/test_machine_text.cpp
    test/test_machine_edit.cpp
    test/test_tips.cpp
    test/test_battery.cpp
    src/launcher/machine_edit.cpp
    src/launcher/battery.cpp
    src/launcher/tips.cpp
    src/storage/image_kind.cpp
    test/test_machine_picture.cpp
    src/launcher/machine_picture.cpp
    src/launcher/learned_systems.cpp
    src/launcher/snapshots.cpp
    src/launcher/state_file.cpp
    src/launcher/picture_raster.cpp
    src/launcher/entry_picture.cpp
    src/launcher/machine_text.cpp
    src/config/machine_folder.cpp
    src/config/pram_file.cpp
    src/launcher/machine_lock.cpp
    test/test_machine_folder.cpp
    test/test_picture_raster.cpp
    test/test_learned_systems.cpp
    test/test_snapshots.cpp
    src/core/model_defs.cpp
    src/core/machine_config.cpp
    src/core/config_loader.cpp
    src/core/memory_size.cpp
    src/core/monitor_sizes.cpp
    src/core/speed.cpp
    test/test_memory_size.cpp
    test/test_speed.cpp
    src/config/mac_file.cpp
    src/config/mac_file_write.cpp
    src/util/exe_path.cpp
    src/guest/guest_dialog.cpp
    src/guest/guest_mem.cpp
    src/guest/guest_screen.cpp
    test/test_guest_dialog.cpp
    test/test_guest_screen.cpp
    test/test_clip_pict.cpp
    src/core/pict_convert.cpp
    test/test_clipboard.cpp
    src/core/extn_clip.cpp
    src/core/extn_clip_pict.cpp
    src/platform/host_pasteboard.cpp
    test/test_disk_cost.cpp
    test/test_port_forward.cpp
    src/devices/port_forward.cpp
    test/test_network.cpp
    src/devices/network.cpp
    src/devices/serial_slirp.cpp
    src/devices/disk_cost.cpp
    test/test_wav_writer.cpp
    src/util/wav_writer.cpp
    test/test_stb_image_impl.cpp
    src/devices/ncr5380.cpp
    test/test_ncr5380.cpp
    test/test_ncr5380_state.cpp
    src/devices/device.cpp
    src/devices/scsi.cpp
    src/devices/scsi_block_device.cpp
    src/devices/scsi_cdrom.cpp
    src/devices/scsi_daynaport.cpp
    src/devices/scsi_disk.cpp
    test/test_scsi_cdrom.cpp
    test/test_scsi_daynaport.cpp
    test/test_scsi_disk.cpp
    test/test_scsi_mac_ii.cpp
    test/test_rom_sums.cpp
    src/devices/rom_sums.cpp
)
target_include_directories(tests PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/libs" "${CMAKE_SOURCE_DIR}/libs/stb" "${CMAKE_SOURCE_DIR}/tools/icon_extract")
target_compile_options(tests PRIVATE -Wall -Wextra -Werror -UNDEBUG)
if(MAXIVMAC_SANITIZE)
    target_compile_options(tests PRIVATE
        -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(tests PRIVATE
        -fsanitize=address,undefined)
endif()
if(SLIRP_FOUND)
    target_sources(tests PRIVATE src/devices/slirp_net.cpp)
    target_link_libraries(tests PRIVATE PkgConfig::SLIRP)
    target_compile_definitions(tests PRIVATE "HAVE_SLIRP=1")
endif()
set_source_files_properties(test/test_stb_image_impl.cpp PROPERTIES
    COMPILE_FLAGS "-Wno-error"
)
add_test(NAME tests COMMAND tests WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

# The CPU core on its own, separate because "tests" replaces it with stubs
add_executable(cpu_tests
    test/test_main.cpp
    test/test_cpu.cpp
    test/test_cpu_68030.cpp
    test/test_faults_68030.cpp
    test/test_mmu_68030.cpp
    test/test_packed_decimal.cpp
    src/cpu/disasm.cpp
    src/cpu/m68k.cpp
    src/cpu/m68k_tables.cpp
    src/cpu/mmu_68030.cpp
    src/cpu/packed_decimal.cpp
    src/cpu/trap_counter.cpp
    src/cpu/trap_defs.cpp
    src/cpu/trap_tracer.cpp
    src/core/diag.cpp
    src/core/state_recorder.cpp
    src/guest/asked_disk.cpp
    src/guest/flush_volumes.cpp
    src/guest/guest_mem.cpp
    src/lang/type_registry.cpp
    src/util/macroman.cpp
)
target_include_directories(cpu_tests PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/libs")
target_compile_options(cpu_tests PRIVATE -UNDEBUG -Wno-write-strings)
if(MAXIVMAC_SANITIZE)
    target_compile_options(cpu_tests PRIVATE
        -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(cpu_tests PRIVATE
        -fsanitize=address,undefined)
endif()
add_test(NAME cpu_tests COMMAND cpu_tests)

# The Egret of the LC and the PMU of the PowerBook 100, each with a real VIA.  They are separate
# because "tests" has no devices
foreach(chip egret pmu)
    add_executable(${chip}_tests
        test/test_main.cpp
        test/test_${chip}.cpp
        src/devices/device.cpp
        src/devices/${chip}.cpp
        src/devices/via.cpp
        src/devices/via_base.cpp
        src/core/diag.cpp
        src/core/ict_scheduler.cpp
        src/core/machine_config.cpp
        src/core/model_defs.cpp
        src/core/wire_bus.cpp
    )
    target_include_directories(${chip}_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/libs" "${CMAKE_SOURCE_DIR}/test")
    target_compile_options(${chip}_tests PRIVATE -UNDEBUG)
    if(MAXIVMAC_SANITIZE)
        target_compile_options(${chip}_tests PRIVATE
            -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(${chip}_tests PRIVATE
            -fsanitize=address,undefined)
    endif()
    add_test(NAME ${chip}_tests COMMAND ${chip}_tests)
endforeach()

# Shell-driven tests that boot the emulator (need data/roms and extras/disks)
if(UNIX)
    add_test(NAME debugger_smoke
        COMMAND bash "${CMAKE_SOURCE_DIR}/test/debugger_smoke.sh" $<TARGET_FILE:maxivmac>
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_test(NAME script_tests
        COMMAND sh "${CMAKE_SOURCE_DIR}/test/run_script_tests.sh" $<TARGET_FILE:maxivmac>
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_test(NAME golden
        COMMAND ${CMAKE_COMMAND} -E env EMU=$<TARGET_FILE:maxivmac>
            sh "${CMAKE_SOURCE_DIR}/test/verify.sh"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_tests_properties(debugger_smoke script_tests golden PROPERTIES TIMEOUT 600)
    # These run one emulator per CPU themselves: ctest -j must not add to that
    set_tests_properties(script_tests golden PROPERTIES RUN_SERIAL ON)
endif()

# ---------------------------------------------------------------------------
# Install: maxivmac.app on macOS, bin/ + share/ elsewhere
# ---------------------------------------------------------------------------
# The app carries its data/ (found next to the executable at run time, see
# ResolveDataDir): debugger definitions, default icons, ROMs, the Tool Disk,
# and the templates of dist/ with their disks.
include(GNUInstallDirs)
if(APPLE)
    set(MAXIVMAC_APP "maxivmac.app")
    install(TARGETS maxivmac RUNTIME DESTINATION "${MAXIVMAC_APP}/Contents/MacOS")
    # Generated with the version at build time (cmake/GenerateVersion.cmake)
    install(FILES "${INFO_PLIST_GENERATED}" DESTINATION "${MAXIVMAC_APP}/Contents")
    install(FILES assets/icons/maxivmac.icns DESTINATION "${MAXIVMAC_APP}/Contents/Resources")
    set(MAXIVMAC_DATA_DEST "${MAXIVMAC_APP}/Contents/Resources/data")
    # Each Mac that runs is an app of its own: a copy of the installed executable, as
    # install(TARGETS) may change it
    set(MACINTOSH_APP "${MAXIVMAC_APP}/Contents/Helpers/Macintosh.app/Contents")
    install(FILES "${CMAKE_BINARY_DIR}/Info-Macintosh.plist"
        DESTINATION "${MACINTOSH_APP}" RENAME Info.plist)
    install(FILES assets/icons/maxivmac.icns DESTINATION "${MACINTOSH_APP}/Resources")
    install(CODE "
        set(APP \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\")
        file(MAKE_DIRECTORY \"\${APP}/${MACINTOSH_APP}/MacOS\")
        file(COPY_FILE \"\${APP}/${MAXIVMAC_APP}/Contents/MacOS/maxivmac\"
            \"\${APP}/${MACINTOSH_APP}/MacOS/Macintosh\")")
else()
    install(TARGETS maxivmac RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    set(MAXIVMAC_DATA_DEST "${CMAKE_INSTALL_DATADIR}/maxivmac/data")
endif()
install(DIRECTORY data/debug data/defaults data/fonts data/roms data/system data/tips
    DESTINATION "${MAXIVMAC_DATA_DEST}")
install(DIRECTORY dist/templates DESTINATION "${MAXIVMAC_DATA_DEST}")
foreach(DISK IN LISTS MAXIVMAC_TEMPLATE_DISKS)
    install(FILES "extras/disks/${DISK}" DESTINATION "${MAXIVMAC_DATA_DEST}/templates/disks")
endforeach()
# Marks an installed data/: its disks are never written
install(FILES dist/installed.txt DESTINATION "${MAXIVMAC_DATA_DEST}" RENAME .installed)
