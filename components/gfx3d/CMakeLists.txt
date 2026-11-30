# Micro OS — the fixed-point 3D math island (plan-gpu, lane G2).
#
# This is a userland library: it has no port-specific code, no libm and no
# floating-point arithmetic in its formulas. The host build and the tests are
# its first gate; a program links it the same way it links any other library.

set(MICRO_OS_GFX3D_SRCS
    src/vec.c
    src/mat.c
    src/raster.c
)

if(ESP_PLATFORM)
    idf_component_register(
        SRCS ${MICRO_OS_GFX3D_SRCS}
        INCLUDE_DIRS "include"
    )

    target_compile_options(${COMPONENT_LIB} PRIVATE -Wextra)
else()
    add_library(microos_gfx3d STATIC ${MICRO_OS_GFX3D_SRCS})
    target_include_directories(microos_gfx3d PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include")
    target_compile_features(microos_gfx3d PUBLIC c_std_11)
endif()
