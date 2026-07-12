cmake_minimum_required(VERSION 3.16)

project(rmcn_physx VERSION 1.0.0 LANGUAGES CXX)

find_package(Threads REQUIRED)

add_library(rmcn_physx STATIC
    src/libunity_resolver.cpp
    src/unity_physx_bridge.cpp
)

add_library(rmcn::physx ALIAS rmcn_physx)

target_include_directories(rmcn_physx
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_compile_features(rmcn_physx PUBLIC cxx_std_17)
target_link_libraries(rmcn_physx PUBLIC Threads::Threads)

option(
    RMCN_PHYSX_BUILD_IMGUI_RENDERER
    "Build the optional ImGui crosshair model renderer"
    OFF
)

if(RMCN_PHYSX_BUILD_IMGUI_RENDERER)
    if(NOT DEFINED IMGUI_INCLUDE_DIR)
        message(FATAL_ERROR
            "Set IMGUI_INCLUDE_DIR to the directory containing imgui.h")
    endif()

    add_library(rmcn_physx_imgui STATIC
        examples/imgui_model_renderer.cpp
        examples/imgui_physx_panel.cpp
    )
    add_library(rmcn::physx_imgui ALIAS rmcn_physx_imgui)
    target_include_directories(rmcn_physx_imgui
        PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/examples
            ${IMGUI_INCLUDE_DIR}
    )
    target_compile_features(rmcn_physx_imgui PUBLIC cxx_std_17)
    target_link_libraries(rmcn_physx_imgui PUBLIC rmcn::physx)
endif()
