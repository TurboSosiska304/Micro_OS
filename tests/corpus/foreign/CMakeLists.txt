# Micro OS — the foreign program of the 2.7 release gate.
#
# Built with the SDK toolchain, outside the kernel CMake tree:
#
#     cmake -B build -S tests/corpus/foreign \
#         -DCMAKE_TOOLCHAIN_FILE=<sdk>/share/microos-toolchain.cmake
#     cmake --build build
#
# The result is build/hello_foreign.mox. The smoke test installs it into a
# disk image with `tools/x86_image.py --program` and boots the machine: the
# kernel is not rebuilt.
cmake_minimum_required(VERSION 3.16)

project(microos_hello_foreign C)

add_executable(hello_foreign hello_foreign.c)
