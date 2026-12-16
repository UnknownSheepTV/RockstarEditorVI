cmake_minimum_required(VERSION 3.20)
project(RockstarEditorVI CXX C)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
set(I third_party/imgui)
set(M third_party/minhook)
add_library(RockstarEditor SHARED
  src/common.cpp src/game.cpp src/spawn.cpp src/car.cpp src/pose.cpp src/clip.cpp src/recorder.cpp src/scene.cpp src/audio.cpp
  src/render.cpp src/input.cpp src/exporter.cpp src/editor.cpp src/ui.cpp
  ${I}/imgui.cpp ${I}/imgui_draw.cpp ${I}/imgui_tables.cpp ${I}/imgui_widgets.cpp ${I}/backends/imgui_impl_dx12.cpp
  ${M}/src/buffer.c ${M}/src/hook.c ${M}/src/trampoline.c ${M}/src/hde/hde64.c)
target_include_directories(RockstarEditor PRIVATE src ${I} ${I}/backends ${M}/include)
target_compile_definitions(RockstarEditor PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A00000C IMGUI_DISABLE_WIN32_DEFAULT_IME_FUNCTIONS)
# /EHa: a fault inside a guarded call still releases locks on its way out
target_compile_options(RockstarEditor PRIVATE /utf-8 /MP /W3 $<$<COMPILE_LANGUAGE:CXX>:/EHa>)
target_link_libraries(RockstarEditor PRIVATE d3d12 dxgi psapi ole32 mmdevapi xaudio2 shell32 user32 runtimeobject)
add_executable(selftest EXCLUDE_FROM_ALL tests/selftest.cpp src/common.cpp src/clip.cpp src/car.cpp src/pose.cpp src/game.cpp src/spawn.cpp ${M}/src/buffer.c ${M}/src/hook.c ${M}/src/trampoline.c ${M}/src/hde/hde64.c)
target_include_directories(selftest PRIVATE src ${M}/include)
target_compile_definitions(selftest PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
target_compile_options(selftest PRIVATE /utf-8 $<$<COMPILE_LANGUAGE:CXX>:/EHa>)
target_link_libraries(selftest PRIVATE psapi user32)
add_executable(exportsim EXCLUDE_FROM_ALL tests/exportsim.cpp src/exporter.cpp src/common.cpp src/clip.cpp src/car.cpp src/pose.cpp src/game.cpp src/spawn.cpp ${M}/src/buffer.c ${M}/src/hook.c ${M}/src/trampoline.c ${M}/src/hde/hde64.c)
target_include_directories(exportsim PRIVATE src ${M}/include)
target_compile_definitions(exportsim PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE _WIN32_WINNT=0x0A00)
target_compile_options(exportsim PRIVATE /utf-8 $<$<COMPILE_LANGUAGE:CXX>:/EHa>)
target_link_libraries(exportsim PRIVATE psapi user32)
