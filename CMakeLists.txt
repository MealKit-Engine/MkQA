# MkQA: views a game's bug reports, crash reports and replays and opens them in MkEditor (SDL3 + Dear ImGui, same framework as
# MkAudio and MkManager). Doesn't link the engine: reads the files the game writes in its user folder (include/mkqa/Reports.h).
#   build.bat                 (Windows: vcvars64 + Ninja, build\windows\bin\MkQA.exe, including tests)
#   cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build/linux && ctest --test-dir build/linux   (build/<os>: windows, linux, macos)
#   cmake --install build --prefix "%LOCALAPPDATA%\MealKit\tools\qa"   (the editor's [Tools] menu finds it there)
cmake_minimum_required(VERSION 3.25)
project(mkqa VERSION 0.20.2 LANGUAGES C CXX)

# Built on its own with clang or GCC: compiles through ccache and links with lld, where they are installed. A host project sets its own.
# Objects fit any folder this repository is checked out to (a git worktree, another machine), so paths are hashed relative to it and no
# precompiled headers are used (SDL's): those hold full paths
if(PROJECT_IS_TOP_LEVEL AND NOT MSVC AND NOT EMSCRIPTEN)
    find_program(MK_CCACHE_PROGRAM ccache)
    if(MK_CCACHE_PROGRAM AND (NOT CMAKE_CXX_COMPILER_LAUNCHER OR CMAKE_CXX_COMPILER_LAUNCHER MATCHES "(^|/)ccache$"))
        execute_process(COMMAND ${MK_CCACHE_PROGRAM} --version OUTPUT_VARIABLE mk_ccache_version ERROR_QUIET)
        if(mk_ccache_version MATCHES "version ([0-9]+\\.[0-9]+)" AND CMAKE_MATCH_1 VERSION_GREATER_EQUAL 4.8) # takes settings as arguments
            set(CMAKE_C_COMPILER_LAUNCHER ${MK_CCACHE_PROGRAM} "base_dir=${CMAKE_SOURCE_DIR}" "hash_dir=false")
            set(CMAKE_CXX_COMPILER_LAUNCHER ${CMAKE_C_COMPILER_LAUNCHER})
            set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
        endif()
    endif()
    find_program(MK_LLD_PROGRAM ld.lld)
    if(MK_LLD_PROGRAM AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        add_link_options(-fuse-ld=lld)
    endif()
endif()

option(MKQA_BUILD_TOOL "Build the MkQA window (SDL3 + Dear ImGui)" ON)

# Tool contract (MealKit-Contract, copied into third_party/mkcontract with that repo's tools/vendor.ps1): files, user folder, manifest rules
set(MKCONTRACT_BUILD_TESTS OFF)
add_subdirectory(third_party/mkcontract)

# Data layer (no window, used by tests)
add_library(mkqa STATIC include/mkqa/Reports.h src/Reports.cpp include/mkqa/Tests.h src/Tests.cpp include/mkqa/Symbols.h src/Symbols.cpp include/mkqa/Triage.h src/Triage.cpp
    include/mkqa/Scenarios.h src/Scenarios.cpp include/mkqa/Runner.h src/Runner.cpp include/mkqa/History.h src/History.cpp include/mkqa/ProjectCheck.h src/ProjectCheck.cpp
    include/mkqa/Build.h src/Build.cpp include/mkqa/Bisect.h src/Bisect.cpp include/mkqa/Mute.h src/Mute.cpp include/mkqa/Health.h src/Health.cpp
    include/mkqa/Notify.h src/Notify.cpp include/mkqa/Coverage.h src/Coverage.cpp include/mkqa/Desync.h src/Desync.cpp include/mkqa/Performance.h src/Performance.cpp include/mkqa/Pictures.h src/Pictures.cpp include/mkqa/Schedule.h src/Schedule.cpp include/mkqa/Balance.h src/Balance.cpp src/Inflate.h src/Inflate.cpp src/Strings.h)
target_include_directories(mkqa PUBLIC include src)
target_include_directories(mkqa SYSTEM PRIVATE third_party/stb) # stb_image.h: only its deflate reader
find_package(Threads REQUIRED)
target_link_libraries(mkqa PUBLIC mkcontract mkkit_strings mkkit_jobs Threads::Threads)
target_compile_features(mkqa PUBLIC cxx_std_20)

if(MKQA_BUILD_TOOL)
    # SDL3 (static, without tests/examples)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
    add_subdirectory(third_party/SDL EXCLUDE_FROM_ALL)

    set(imgui_dir ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui)
    add_library(mkqa_imgui STATIC
        ${imgui_dir}/imgui.cpp ${imgui_dir}/imgui_draw.cpp ${imgui_dir}/imgui_tables.cpp ${imgui_dir}/imgui_widgets.cpp
        ${imgui_dir}/backends/imgui_impl_sdl3.cpp ${imgui_dir}/backends/imgui_impl_sdlrenderer3.cpp)
    target_include_directories(mkqa_imgui PUBLIC ${imgui_dir} ${imgui_dir}/backends)
    target_link_libraries(mkqa_imgui PUBLIC SDL3::SDL3-static)
    if(MSVC)
        target_compile_options(mkqa_imgui PRIVATE /utf-8)
    endif()

    add_executable(MkQA WIN32 tool/main.cpp tool/Cli.h tool/Cli.cpp tool/App.h tool/App.cpp tool/AppReports.cpp tool/AppTests.cpp tool/AppTestKinds.cpp tool/Loader.h tool/Loader.cpp tool/Reasons.h tool/Reasons.cpp)
    target_link_libraries(MkQA PRIVATE mkqa mkqa_imgui mkkit_sdl_app mkkit_jobs SDL3::SDL3-static)
    target_compile_definitions(MkQA PRIVATE MKQA_VERSION="${PROJECT_VERSION}")
    set_target_properties(MkQA PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    foreach(config Debug Release RelWithDebInfo MinSizeRel)
        string(TOUPPER ${config} upper)
        set_target_properties(MkQA PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${upper} ${CMAKE_BINARY_DIR}/bin)
    endforeach()

    # Manifest next to the program (MealKit tool contract). exe is written without an extension, .exe is appended on Windows
    set(MKQA_VERSION ${PROJECT_VERSION})
    configure_file(tool/mealkit-tool.txt ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt @ONLY)
    if(WIN32)
        file(READ ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt manifest)
        string(REPLACE "exe MkQA\n" "exe MkQA.exe\n" manifest "${manifest}")
        file(WRITE ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt "${manifest}")
    endif()
    install(TARGETS MkQA RUNTIME DESTINATION .)
    # Icon font (engine docs/TOOL_DESIGN.md section 2): read from beside the executable, so it is copied there and installed with it
    add_custom_command(TARGET MkQA POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/fluent-icons/FluentSystemIcons-Regular.ttf $<TARGET_FILE_DIR:MkQA>)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/fluent-icons/FluentSystemIcons-Regular.ttf DESTINATION .)
    # UI font (Pretendard), read from beside the icon font
    add_custom_command(TARGET MkQA POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pretendard/Pretendard-Regular.ttf
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pretendard/Pretendard-SemiBold.ttf $<TARGET_FILE_DIR:MkQA>)
    install(FILES
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pretendard/Pretendard-Regular.ttf
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pretendard/Pretendard-SemiBold.ttf DESTINATION .)
    install(FILES ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt DESTINATION .)
endif()

# Tool kit (MkKit, copied into third_party/mkkit with that repo's tools/vendor.ps1): look, widgets, language, window shell
if(MKQA_BUILD_TOOL)
    set(MKKIT_IMGUI_TARGET mkqa_imgui)
endif()
set(MKKIT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/mkkit" CACHE PATH "MkKit sources (a checkout while working on both)")
add_subdirectory(${MKKIT_DIR} ${CMAKE_CURRENT_BINARY_DIR}/mkkit)
if(MKQA_BUILD_TOOL)
    mkkit_app_strings(MkQA strings) # language files, read from beside the executable
endif()

foreach(target mkqa MkQA)
    if(NOT TARGET ${target})
        continue()
    endif()
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endforeach()

enable_testing()
add_executable(mkqa_tests tests/QaTests.cpp tool/Reasons.h tool/Reasons.cpp)
target_link_libraries(mkqa_tests PRIVATE mkqa)
target_compile_definitions(mkqa_tests PRIVATE MKQA_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
if(MSVC)
    target_compile_options(mkqa_tests PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(mkqa_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME mkqa_tests COMMAND mkqa_tests)
# Broken recordings and reports (mkcontract/Fuzz.h, MealKit-Contract docs/CONTRACT.md "Fuzzing")
add_executable(mkqa_fuzz tests/FuzzTests.cpp)
target_link_libraries(mkqa_fuzz PRIVATE mkqa)
if(MSVC)
    target_compile_options(mkqa_fuzz PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(mkqa_fuzz PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME mkqa_fuzz COMMAND mkqa_fuzz WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
if(MKQA_BUILD_TOOL)
    find_package(Threads REQUIRED)
    add_executable(mkqa_loader_test tests/LoaderTest.cpp tool/Loader.h tool/Loader.cpp)
    target_include_directories(mkqa_loader_test PRIVATE tool)
    target_link_libraries(mkqa_loader_test PRIVATE mkqa SDL3::SDL3-static Threads::Threads)
    if(MSVC)
        target_compile_options(mkqa_loader_test PRIVATE /W4 /permissive- /utf-8)
        target_compile_definitions(mkqa_loader_test PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(mkqa_loader_test PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME mkqa_loader_test COMMAND mkqa_loader_test)
endif()

if(TARGET MkQA)
    # App icon on the window outside Windows, and beside the exe for the Linux .desktop entry (engine docs/TOOL_DESIGN.md section 5)
    mkkit_embed_file(MkQA tool/res/MkQA.png kAppIconPng)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/tool/res/MkQA.png DESTINATION .)
    add_custom_command(TARGET MkQA POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/tool/res/MkQA.png $<TARGET_FILE_DIR:MkQA>) # in the packaged bin folder
endif()
if(WIN32 AND TARGET MkQA)
    target_sources(MkQA PRIVATE tool/res/MkQA.rc) # app icon (engine docs/TOOL_DESIGN.md section 5)
    # rc.exe reports no dependencies: without this a regenerated icon never reaches the exe
    set_source_files_properties(tool/res/MkQA.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tool/res/MkQA.ico")
endif()

# The window as approved in tests/window (MkKit cmake/Golden.cmake; approve a change with MKKIT_GOLDEN_UPDATE=1)
if(TARGET MkQA AND NOT CMAKE_CROSSCOMPILING) # RunGolden starts the program itself, past Wine
    include(${MKKIT_DIR}/cmake/Golden.cmake)
    mkkit_golden_test(mkqa_window_dark MkQA tests/window/dark.png ARGS --project project --tests --select bot_falls --frames 40 --size 1200x760)
    mkkit_golden_test(mkqa_window_light MkQA tests/window/light.png ARGS --project project --tests --select "match_flow [seed 1]" --frames 40 --size 1200x760 --theme light)
    mkkit_golden_test(mkqa_window_checklists MkQA tests/window/checklists.png ARGS --project project --command Checklists --frames 40 --size 1200x760 --theme contrast --text-size 125)
endif()

# Licenses of everything linked or bundled (tools/gen_notices.ps1 writes the file): beside the program, so every package has it
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.txt ${CMAKE_BINARY_DIR}/bin/THIRD_PARTY_NOTICES.txt COPYONLY)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.txt DESTINATION .)
find_program(MK_POWERSHELL NAMES pwsh powershell)
if(MK_POWERSHELL) # fails when a dependency has no license entry or the file is out of date
    add_test(NAME mkqa_notices COMMAND ${MK_POWERSHELL} -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_notices.ps1 -Check)
else()
    message(STATUS "No PowerShell: the mkqa_notices test is left out")
endif()
