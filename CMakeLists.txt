cmake_minimum_required(VERSION 3.20)
project(StarWolvesDX11 LANGUAGES CXX C)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "StarWolvesDX11 must be built for 32-bit x86 (Win32). Use -A Win32 or vcvars32.bat.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Put d3d9.dll directly into build/ regardless of single/multi-config generator
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
foreach(OUTPUTCONFIG IN ITEMS DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${OUTPUTCONFIG} "${CMAKE_BINARY_DIR}")
endforeach()

include(FetchContent)

# Dear ImGui v1.91.8
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.8
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(imgui)

add_library(imgui STATIC
    "${imgui_SOURCE_DIR}/imgui.cpp"
    "${imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${imgui_SOURCE_DIR}/imgui_demo.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_dx12.cpp"
)
target_include_directories(imgui PUBLIC
    "${imgui_SOURCE_DIR}"
    "${imgui_SOURCE_DIR}/backends"
)
target_compile_definitions(imgui PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)

# MinHook v1.3.3
FetchContent_Declare(
    minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG v1.3.3
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(minhook)

add_library(minhook STATIC
    "${minhook_SOURCE_DIR}/src/buffer.c"
    "${minhook_SOURCE_DIR}/src/hook.c"
    "${minhook_SOURCE_DIR}/src/trampoline.c"
    "${minhook_SOURCE_DIR}/src/hde/hde32.c"
)
target_include_directories(minhook PUBLIC
    "${minhook_SOURCE_DIR}/include"
)

add_library(d3d9 SHARED
    src/dllmain.cpp
    src/config/Logger.cpp
    src/config/Config.cpp
    src/hooks/EngineHooks.cpp
    src/dx11/DX11Pipeline.cpp
    src/dx11/DX11PostProcess.cpp
    src/dx11/DX11Backend.cpp
    src/dx12/DX12ShaderCompiler.cpp
    src/dx12/DX12Pipeline.cpp
    src/dx12/DX12PostProcess.cpp
    src/dx12/DX12Backend.cpp
    src/d3d9/ProxyD3D9.cpp
    src/d3d9/ProxyBuffers9.cpp
    src/d3d9/ProxyTexture9.cpp
    src/d3d9/ProxyDevice9.cpp
    src/ui/DebugOverlay.cpp
    src/d3d9/d3d9.def
)

set_target_properties(d3d9 PROPERTIES
    OUTPUT_NAME "d3d9"
    PREFIX ""
)

target_include_directories(d3d9 PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_definitions(d3d9 PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS
    DIRECT3D_VERSION=0x0900
)

if(MSVC)
    target_compile_options(d3d9 PRIVATE /W3 /MP /EHsc)
endif()

target_link_libraries(d3d9 PRIVATE
    d3d11
    dxgi
    d3dcompiler
    user32
    gdi32
    imgui
    minhook
)
