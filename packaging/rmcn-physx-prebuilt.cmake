get_filename_component(
    RMCN_PHYSX_PREBUILT_ROOT
    "${CMAKE_CURRENT_LIST_DIR}"
    ABSOLUTE
)

add_library(rmcn_physx_prebuilt STATIC IMPORTED GLOBAL)
set_target_properties(rmcn_physx_prebuilt PROPERTIES
    IMPORTED_LOCATION
        "${RMCN_PHYSX_PREBUILT_ROOT}/lib/arm64-v8a/librmcn_physx.a"
    INTERFACE_INCLUDE_DIRECTORIES
        "${RMCN_PHYSX_PREBUILT_ROOT}/include"
)
add_library(rmcn::physx_prebuilt ALIAS rmcn_physx_prebuilt)

add_library(rmcn_physx_full_prebuilt STATIC IMPORTED GLOBAL)
set_target_properties(rmcn_physx_full_prebuilt PROPERTIES
    IMPORTED_LOCATION
        "${RMCN_PHYSX_PREBUILT_ROOT}/lib/arm64-v8a/librmcn_physx_full.a"
    INTERFACE_INCLUDE_DIRECTORIES
        "${RMCN_PHYSX_PREBUILT_ROOT}/include;${RMCN_PHYSX_PREBUILT_ROOT}/include/imgui"
)
add_library(rmcn::physx_full_prebuilt ALIAS rmcn_physx_full_prebuilt)
