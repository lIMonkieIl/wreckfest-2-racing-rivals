cmake_minimum_required(VERSION 3.20)
project(RacingRivals VERSION 1.0.0 LANGUAGES C CXX RC)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Racing Rivals requires 64-bit Windows.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
enable_testing()

file(GLOB MINHOOK_SOURCES third_party/minhook/src/*.c)
add_library(minhook STATIC ${MINHOOK_SOURCES} third_party/minhook/src/hde/hde64.c)
target_include_directories(minhook PUBLIC third_party/minhook/include)

add_library(imgui STATIC
  third_party/imgui/imgui.cpp
  third_party/imgui/imgui_draw.cpp
  third_party/imgui/imgui_tables.cpp
  third_party/imgui/imgui_widgets.cpp
  third_party/imgui/backends/imgui_impl_dx12.cpp)
target_include_directories(imgui PUBLIC third_party/imgui third_party/imgui/backends)

add_library(rivals_core STATIC src/core.cpp src/platform.cpp src/game.cpp src/settings_page.cpp)
target_include_directories(rivals_core PUBLIC src)
target_compile_definitions(rivals_core PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
target_compile_options(rivals_core PRIVATE /W4 /utf-8)

# Reusable host that adds one category per mod to the game's Settings screen.
add_library(mod_settings_host STATIC src/settings_host/noesis.cpp src/settings_host/host.cpp
  src/settings_host/game_host.cpp)
target_include_directories(mod_settings_host PUBLIC src PRIVATE src/settings_host)
target_compile_definitions(mod_settings_host PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
target_compile_options(mod_settings_host PRIVATE /W4 /utf-8)

configure_file(src/version.rc.in ${CMAKE_BINARY_DIR}/generated/version.rc @ONLY)

function(add_racingrivals target)
  add_library(${target} SHARED src/plugin.cpp src/renderer.cpp ${ARGN})
  target_link_libraries(${target} PRIVATE rivals_core mod_settings_host minhook imgui d3d12 dxgi d3dcompiler dxguid user32 gdi32)
  target_compile_definitions(${target} PRIVATE RACINGRIVALS_VERSION="${PROJECT_VERSION}")
  target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4 /utf-8>)
  set_target_properties(${target} PROPERTIES SUFFIX ".asi")
endfunction()

add_racingrivals(RacingRivals ${CMAKE_BINARY_DIR}/generated/version.rc)
# The same plugin with extra exports for the integration tests. Not packaged.
add_racingrivals(RacingRivalsTest)
target_compile_definitions(RacingRivalsTest PRIVATE RACINGRIVALS_TEST_BUILD)

set(WRECKFEST_GAME_DIR "C:/Program Files (x86)/Steam/steamapps/common/Wreckfest 2" CACHE PATH "Wreckfest 2 installation used for read-only compatibility tests")

add_executable(core_tests tests/core_tests.cpp)
target_link_libraries(core_tests PRIVATE rivals_core)
target_compile_options(core_tests PRIVATE /W4 /utf-8)
add_test(NAME core_tests COMMAND core_tests ${CMAKE_BINARY_DIR}/core-test)

add_executable(game_tests tests/game_tests.cpp)
target_link_libraries(game_tests PRIVATE rivals_core)
target_compile_options(game_tests PRIVATE /W4 /utf-8)
if(EXISTS "${WRECKFEST_GAME_DIR}/Wreckfest2.exe")
  add_test(NAME game_tests COMMAND game_tests "${WRECKFEST_GAME_DIR}/Wreckfest2.exe")
else()
  add_test(NAME game_tests COMMAND game_tests)
endif()

add_library(other_mod SHARED tests/other_mod.cpp src/renderer.cpp)
target_link_libraries(other_mod PRIVATE rivals_core mod_settings_host minhook imgui d3d12 dxgi d3dcompiler dxguid user32 gdi32)
target_include_directories(other_mod PRIVATE src/settings_host)
target_compile_definitions(other_mod PRIVATE RACINGRIVALS_TEST_BUILD)
target_compile_options(other_mod PRIVATE /W4 /utf-8)
set_target_properties(other_mod PROPERTIES SUFFIX ".asi")

add_executable(settings_tests tests/settings_tests.cpp tests/settings_test_page.cpp)
target_link_libraries(settings_tests PRIVATE rivals_core mod_settings_host user32)
target_include_directories(settings_tests PRIVATE src/settings_host)
target_compile_options(settings_tests PRIVATE /W4 /utf-8)
add_dependencies(settings_tests RacingRivalsTest other_mod)
add_test(NAME settings_tests COMMAND settings_tests "${WRECKFEST_GAME_DIR}/Noesis.dll" ${CMAKE_BINARY_DIR}/settings-test $<TARGET_FILE:RacingRivalsTest>)
foreach(order rivals-first other-first)
  add_test(NAME settings_${order} COMMAND settings_tests "${WRECKFEST_GAME_DIR}/Noesis.dll" ${CMAKE_BINARY_DIR}/settings-${order} $<TARGET_FILE:RacingRivalsTest> $<TARGET_FILE:other_mod> ${order})
endforeach()

add_executable(render_tests tests/render_tests.cpp)
target_link_libraries(render_tests PRIVATE rivals_core d3d12 dxgi user32)
target_compile_options(render_tests PRIVATE /W4 /utf-8)
add_dependencies(render_tests RacingRivalsTest RacingRivals other_mod)
add_test(NAME render_tests COMMAND render_tests $<TARGET_FILE:RacingRivalsTest> ${CMAKE_BINARY_DIR}/render-test "${WRECKFEST_GAME_DIR}" $<TARGET_FILE:RacingRivals>)
foreach(order other-first rivals-first together)
  add_test(NAME render_${order} COMMAND render_tests $<TARGET_FILE:RacingRivalsTest> ${CMAKE_BINARY_DIR}/render-${order} "${WRECKFEST_GAME_DIR}" $<TARGET_FILE:RacingRivals> $<TARGET_FILE:other_mod> ${order})
endforeach()
