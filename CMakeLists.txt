cmake_minimum_required(VERSION 3.16)

project(rmcn_physx VERSION 1.1.0 LANGUAGES CXX)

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
    RMCN_PHYSX_BUILD_FULL
    "Build the ready-to-link PhysX + ImGui bundled static library"
    ON
)

if(RMCN_PHYSX_BUILD_FULL)
    add_library(rmcn_physx_full STATIC
        src/libunity_resolver.cpp
        src/unity_physx_bridge.cpp
        examples/imgui_model_renderer.cpp
        examples/imgui_physx_panel.cpp
        third_party/imgui/imgui.cpp
        third_party/imgui/imgui_draw.cpp
        third_party/imgui/imgui_tables.cpp
        third_party/imgui/imgui_widgets.cpp
    )
    add_library(rmcn::physx_full ALIAS rmcn_physx_full)
    target_include_directories(rmcn_physx_full
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui>
            $<INSTALL_INTERFACE:include>
    )
    target_compile_features(rmcn_physx_full PUBLIC cxx_std_17)
    target_link_libraries(rmcn_physx_full PUBLIC Threads::Threads)
endif()
