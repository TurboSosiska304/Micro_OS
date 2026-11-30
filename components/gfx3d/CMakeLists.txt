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
    # The board is a compatibility port with no 3D in its plan (ADR 0018 g6,
    # docs/plan-gpu.md): the rasterizer needs 128-bit integers for the
    # barycentric weights and the compiler of the ESP32 has none, so the
    # component carries no source there. The kernel of the board is built
    # without it, and the host build - the one the tests and the programs of
    # x86-64 link - is untouched.
    idf_component_register(
        SRCS
        INCLUDE_DIRS "include"
    )
else()
    add_library(microos_gfx3d STATIC ${MICRO_OS_GFX3D_SRCS})
    target_include_directories(microos_gfx3d PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include")
    target_compile_features(microos_gfx3d PUBLIC c_std_11)
endif()
