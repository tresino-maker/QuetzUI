cmake_minimum_required(VERSION 3.25)
project(QuetzUI LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "QuetzUI must be built as 32-bit (x86) for FFXI / Windower 4!")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(LUACORE_DEF "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lua51/LuaCore.def")
set(LUACORE_LIB "${CMAKE_CURRENT_BINARY_DIR}/LuaCore.lib")

add_custom_command(
    OUTPUT "${LUACORE_LIB}"
    COMMAND lib.exe /nologo "/def:${LUACORE_DEF}" /machine:x86 "/out:${LUACORE_LIB}"
    DEPENDS "${LUACORE_DEF}"
    COMMENT "Generating LuaCore.lib import library from LuaCore.def"
)
add_custom_target(luacore_implib DEPENDS "${LUACORE_LIB}")

set(ADDON_LIBS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../libs")

set(MINHOOK_SOURCES
    third_party/minhook/buffer.c
    third_party/minhook/hook.c
    third_party/minhook/trampoline.c
    third_party/minhook/hde/hde32.c
)

set(IMGUI_SOURCES
    third_party/imgui/imgui.cpp
    third_party/imgui/imgui_draw.cpp
    third_party/imgui/imgui_tables.cpp
    third_party/imgui/imgui_widgets.cpp
    third_party/imgui/imgui_impl_win32.cpp
)

# ---------------------------------------------------------------------------
# Target 1: Thin pinned Host (_QuetzUI.dll)
# Owns MinHook (EndScene/Reset/SetTransform/XInputGetState), WndProc, logger,
# and shadow-copy hot-reloader for _QuetzUI_ui.dll.
# ---------------------------------------------------------------------------
add_library(_QuetzUI SHARED
    src/host_main.cpp
    src/logger.cpp
    src/ffxi_hooks.cpp
    src/controller_hook.cpp
    src/d3d8_hook.cpp
    src/input_hook.cpp
    ${MINHOOK_SOURCES}
)
add_dependencies(_QuetzUI luacore_implib)
set_target_properties(_QuetzUI PROPERTIES PREFIX "" OUTPUT_NAME "_QuetzUI")
target_include_directories(_QuetzUI PRIVATE src third_party/minhook third_party/lua51)
target_compile_definitions(_QuetzUI PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
if(MSVC)
    target_compile_options(_QuetzUI PRIVATE /W3 /O2 /EHsc)
endif()
target_link_libraries(_QuetzUI PRIVATE "${LUACORE_LIB}" user32)

add_custom_command(TARGET _QuetzUI POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ADDON_LIBS_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:_QuetzUI>" "${ADDON_LIBS_DIR}/_QuetzUI.dll"
    COMMENT "Copying Host _QuetzUI.dll to libs/"
)

# ---------------------------------------------------------------------------
# Target 2: Hot-Reloadable UI Payload (_QuetzUI_ui.dll)
# Owns Dear ImGui, DX8 renderer, Macro Bars, Targeting HUD, and Action Menus.
# Safe to rebuild and copy while FFXI is running (Host loads shadow copies).
# ---------------------------------------------------------------------------
add_library(_QuetzUI_ui SHARED
    src/payload_main.cpp
    src/imgui_impl_dx8.cpp
    src/ffxi_map.cpp
    src/ui_assets.cpp
    src/ui_overlay.cpp
    src/ui_quick_bar.cpp
    src/ui_main_menu.cpp
    ${IMGUI_SOURCES}
)
set_target_properties(_QuetzUI_ui PROPERTIES PREFIX "" OUTPUT_NAME "_QuetzUI_ui")
target_include_directories(_QuetzUI_ui PRIVATE src third_party/imgui)
target_compile_definitions(_QuetzUI_ui PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
if(MSVC)
    target_compile_options(_QuetzUI_ui PRIVATE /W3 /O2 /EHsc)
endif()
target_link_libraries(_QuetzUI_ui PRIVATE user32 gdi32 dwmapi windowscodecs ole32)

add_custom_command(TARGET _QuetzUI_ui POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ADDON_LIBS_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:_QuetzUI_ui>" "${ADDON_LIBS_DIR}/_QuetzUI_ui.dll"
    COMMENT "Copying Payload _QuetzUI_ui.dll to libs/"
)
