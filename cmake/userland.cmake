# Micro OS — the recipe of a program and of a ported library.
#
# A program of the x86-64 port is not a CMake executable of the host: it is
# linked with -nostdlib for the window of the machine, against the library of
# `components/libc/user`, and turned into a MOX1 image by `tools/mkprog.sh`.
# The link and the image are one call of `tools/link_program.sh`: the flags of
# the format live there, and so does the check that the text has really landed
# at the base of the window plus the header (a linker of another version may
# move it). The same recipe serves a program of the tree and a program that
# was ported from somebody else (zlib today, Lua and the next one tomorrow),
# so the steps live here and not in the file of one program.
#
# The caller names the flags and the paths, because they are the contract of
# its machine, and this module names only the steps:
#
#   MICROOS_USERLAND_CFLAGS   the flags of a guest object (no -c, no -o)
#   MICROOS_PROGRAM_CFLAGS    the same plus -c, for one file of a program
#   MICROOS_KERNEL_INCLUDE    the headers of the ABI (kernel/ksys.h)
#   MICROOS_LIBC_USER_DIR     components/libc/user
#   MICROOS_PROGRAM_DIR       the directory of the program.ld and prog.h
#   MICROOS_PROGRAM_BASE      the base of the window of the port
#   MICROOS_MKPROG            tools/mkprog.sh
#   MICROOS_LINK_PROGRAM      tools/link_program.sh
#
# A ported library is a static archive of the objects of the guest, built by
# the same compiler with the same flags. It is linked into the program and
# nothing of the host libc enters the image: the archive may reference only
# the calls of `components/libc/user` and the door of the port.

# The runtime of every program: the entry, the door, the formatter, the
# strings, the streams and the arena. A program carries its own copy, which
# is what "statically linked" means on this machine.
set(MICROOS_LIBC_USER_SOURCES
    "${MICROOS_LIBC_USER_DIR}/src/start.c"
    "${MICROOS_LIBC_USER_DIR}/src/syscall.c"
    "${MICROOS_LIBC_USER_DIR}/src/stdio.c"
    "${MICROOS_LIBC_USER_DIR}/src/string.c"
    "${MICROOS_LIBC_USER_DIR}/src/errno.c"
    "${MICROOS_LIBC_USER_DIR}/src/atexit.c"
    "${MICROOS_LIBC_USER_DIR}/src/path.c"
    "${MICROOS_LIBC_USER_DIR}/src/signal.c"
)

# The headers the runtime and the program include. A custom command does not
# get a depfile from CMake, so a change to one of them is named here: without
# it a rebuild after an edit of `ulibc.h` would keep the old object.
set(MICROOS_LIBC_USER_HEADERS
    "${MICROOS_LIBC_USER_DIR}/include/ulibc.h"
    "${MICROOS_LIBC_USER_DIR}/include/assert.h"
    "${MICROOS_LIBC_USER_DIR}/include/ctype.h"
    "${MICROOS_LIBC_USER_DIR}/include/errno.h"
    "${MICROOS_LIBC_USER_DIR}/include/fcntl.h"
    "${MICROOS_LIBC_USER_DIR}/include/locale.h"
    "${MICROOS_LIBC_USER_DIR}/include/math.h"
    "${MICROOS_LIBC_USER_DIR}/include/setjmp.h"
    "${MICROOS_LIBC_USER_DIR}/include/signal.h"
    "${MICROOS_LIBC_USER_DIR}/include/stdio.h"
    "${MICROOS_LIBC_USER_DIR}/include/stdlib.h"
    "${MICROOS_LIBC_USER_DIR}/include/string.h"
    "${MICROOS_LIBC_USER_DIR}/include/time.h"
    "${MICROOS_LIBC_USER_DIR}/include/unistd.h"
    "${MICROOS_LIBC_USER_DIR}/include/sys/types.h"
    "${MICROOS_LIBC_USER_DIR}/include/sys/param.h"
    "${MICROOS_LIBC_USER_DIR}/include/sys/stat.h"
    "${MICROOS_LIBC_USER_DIR}/include/sys/wait.h"
    "${MICROOS_LIBC_USER_DIR}/include/sys/time.h"
    "${MICROOS_LIBC_USER_DIR}/include/utime.h"
    "${MICROOS_LIBC_USER_DIR}/include/sys/resource.h"
    "${MICROOS_LIBC_USER_DIR}/include/sys/ioctl.h"
    "${MICROOS_LIBC_USER_DIR}/include/sys/sysmacros.h"
    "${MICROOS_LIBC_USER_DIR}/include/dirent.h"
    "${MICROOS_LIBC_USER_DIR}/include/fnmatch.h"
    "${MICROOS_LIBC_USER_DIR}/include/getopt.h"
    "${MICROOS_LIBC_USER_DIR}/include/glob.h"
    "${MICROOS_LIBC_USER_DIR}/include/grp.h"
    "${MICROOS_LIBC_USER_DIR}/include/inttypes.h"
    "${MICROOS_LIBC_USER_DIR}/include/libgen.h"
    "${MICROOS_LIBC_USER_DIR}/include/limits.h"
    "${MICROOS_LIBC_USER_DIR}/include/pwd.h"
    "${MICROOS_LIBC_USER_DIR}/include/poll.h"
    "${MICROOS_LIBC_USER_DIR}/include/sys/mman.h"
    "${MICROOS_LIBC_USER_DIR}/include/regex.h"
    "${MICROOS_LIBC_USER_DIR}/include/stdint.h"
    "${MICROOS_LIBC_USER_DIR}/include/strings.h"
    "${MICROOS_LIBC_USER_DIR}/include/termios.h"
    "${MICROOS_LIBC_USER_DIR}/include/termcap.h"
    # The headers of the library that are its own and not a part of the
    # interface a program includes: the state of a stream, the seam of the
    # formatter with the number with a point, and the calls its files share.
    # They are named for the same reason as the others: a custom command gets
    # no depfile from CMake.
    "${MICROOS_LIBC_USER_DIR}/src/file_private.h"
    "${MICROOS_LIBC_USER_DIR}/src/format_float.h"
    "${MICROOS_LIBC_USER_DIR}/src/ulibc_internal.h"
)

# A static library of the guest. The sources are the ones of the third-party
# directory; INCLUDES and DEFINES are the port layer of that directory. The
# archive is not linked by CMake into anything: it is a file that a program
# of the port names in its own link, so the host libc of the build machine is
# never asked for a symbol.
function(microos_userland_library name)
    cmake_parse_arguments(LIB "FLOAT" "" "SOURCES;INCLUDES;DEFINES;COMPILE_OPTIONS" ${ARGN})

    if(NOT LIB_SOURCES)
        message(FATAL_ERROR "microos_userland_library(${name}): no sources")
    endif()

    if(LIB_FLOAT)
        set(guest_flags ${MICROOS_FLOAT_CFLAGS})
    else()
        set(guest_flags ${MICROOS_USERLAND_CFLAGS})
    endif()

    add_library(${name} STATIC ${LIB_SOURCES})
    target_compile_options(${name} PRIVATE ${guest_flags} ${LIB_COMPILE_OPTIONS})
    target_include_directories(${name} PRIVATE
        "${MICROOS_KERNEL_INCLUDE}"
        "${MICROOS_LIBC_USER_DIR}/include"
        ${LIB_INCLUDES}
    )
    target_compile_definitions(${name} PRIVATE ${LIB_DEFINES})
    set_target_properties(${name} PROPERTIES
        C_STANDARD 23
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
        POSITION_INDEPENDENT_CODE OFF
    )
endfunction()

# A program of the port: the runtime, the file of the program, the libraries
# it names, the script of the window and the image of the format. The entry
# is `_start` of the runtime (ADR 0016), so `main` is a function of the
# program and not the place the port enters. `MAIN` names the source of the
# program: the tree keeps it in `programs/<name>.c`, and a ported tool names
# the file of third_party while the image keeps its own name (`/bin/ls`).
#
# A program whose text is near the limit of the image is built with
# `GC_SECTIONS`: every function and every object is a section of its own, and
# the linker of the window drops the ones no call reaches. It is the size flag
# of a ported library whose engine is bigger than the program around it.
function(microos_add_userland_program name)
    cmake_parse_arguments(PROG "FLOAT;GC_SECTIONS" "MAIN"
        "LIBRARIES;INCLUDES;DEFINES;SOURCES;COMPILE_OPTIONS" ${ARGN})

    # A program of the tree puts its `main` in `programs/<name>.c`; a ported
    # tool names the file it came from instead, because the name of the image
    # and the name of the source in third_party are not the same.
    set(source "${MICROOS_PROGRAM_DIR}/${name}.c")
    if(PROG_MAIN)
        set(source "${PROG_MAIN}")
    endif()
    set(image "${CMAKE_BINARY_DIR}/${name}.mox")
    set(objects)
    set(runtime_sources ${MICROOS_LIBC_USER_SOURCES} ${PROG_SOURCES})
    if(PROG_FLOAT)
        set(compile_flags ${MICROOS_FLOAT_PROGRAM_CFLAGS} ${PROG_COMPILE_OPTIONS})
    else()
        set(compile_flags ${MICROOS_PROGRAM_CFLAGS} ${PROG_COMPILE_OPTIONS})
    endif()
    set(link_flags)
    if(PROG_GC_SECTIONS)
        list(APPEND compile_flags -ffunction-sections -fdata-sections)
        list(APPEND link_flags -Wl,--gc-sections)
    endif()
    set(include_flags
        -I "${MICROOS_KERNEL_INCLUDE}"
        -I "${MICROOS_PROGRAM_DIR}"
        -I "${MICROOS_LIBC_USER_DIR}/include"
    )
    foreach(directory ${PROG_INCLUDES})
        list(APPEND include_flags -I "${directory}")
    endforeach()
    foreach(definition ${PROG_DEFINES})
        list(APPEND compile_flags -D ${definition})
    endforeach()

    set(dependencies
        "${source}"
        "${MICROOS_PROGRAM_DIR}/program.ld"
        "${MICROOS_PROGRAM_DIR}/prog.h"
        "${MICROOS_KERNEL_INCLUDE}/kernel/ksys.h"
        "${MICROOS_MKPROG}"
        ${runtime_sources}
        ${MICROOS_LIBC_USER_HEADERS}
    )

    foreach(runtime ${runtime_sources})
        get_filename_component(stem "${runtime}" NAME_WE)
        set(object "${CMAKE_BINARY_DIR}/${name}_${stem}.o")
        add_custom_command(
            OUTPUT "${object}"
            COMMAND ${CMAKE_C_COMPILER} ${compile_flags} ${include_flags}
                    -o "${object}" "${runtime}"
            DEPENDS "${runtime}" ${MICROOS_LIBC_USER_HEADERS}
            COMMENT "compiling ${stem} for /bin/${name}"
            VERBATIM
        )
        list(APPEND objects "${object}")
    endforeach()

    set(program_object "${CMAKE_BINARY_DIR}/${name}.o")
    add_custom_command(
        OUTPUT "${program_object}"
        COMMAND ${CMAKE_C_COMPILER} ${compile_flags} ${include_flags}
                -o "${program_object}" "${source}"
        DEPENDS "${source}" "${MICROOS_PROGRAM_DIR}/prog.h"
                "${MICROOS_KERNEL_INCLUDE}/kernel/ksys.h"
                ${MICROOS_LIBC_USER_HEADERS}
        COMMENT "compiling /bin/${name}"
        VERBATIM
    )
    list(APPEND objects "${program_object}")

    set(archives)
    foreach(library ${PROG_LIBRARIES})
        list(APPEND archives "$<TARGET_FILE:${library}>")
        list(APPEND dependencies ${library})
    endforeach()

    add_custom_command(
        OUTPUT "${image}"
        COMMAND sh "${MICROOS_LINK_PROGRAM}" --cc "${CMAKE_C_COMPILER}"
                --script "${MICROOS_PROGRAM_DIR}/program.ld" --entry _start
                --out "${name}.mox" --base ${MICROOS_PROGRAM_BASE} --arch x86-64
                --mkprog "${MICROOS_MKPROG}"
                -- ${link_flags} ${objects} ${archives}
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
        DEPENDS ${objects} ${dependencies} ${archives} "${MICROOS_LINK_PROGRAM}"
        COMMENT "linking the image of /bin/${name}"
        VERBATIM
    )

    set(MICROOS_PROGRAM_IMAGES ${MICROOS_PROGRAM_IMAGES} "${image}" PARENT_SCOPE)
endfunction()

# A program of the port linked dynamically against libc.mox (MOX2, D5/D9).
# Only start.c is carried in the image; libc symbols are imported at load.
# The link uses the libc.so stub for symbol resolution and mkprog_mox2.py to
# emit the MOX2 image with relocations.
function(microos_add_mox2_program name)
    cmake_parse_arguments(PROG "FLOAT" "MAIN" "SOURCES;COMPILE_OPTIONS" ${ARGN})

    set(source "${MICROOS_PROGRAM_DIR}/${name}.c")
    if(PROG_MAIN)
        set(source "${PROG_MAIN}")
    endif()
    set(image "${CMAKE_BINARY_DIR}/${name}.mox")
    set(elf "${CMAKE_BINARY_DIR}/${name}.elf")
    set(start_src "${MICROOS_LIBC_USER_DIR}/src/start.c")
    set(start_obj "${CMAKE_BINARY_DIR}/${name}_start.o")
    set(prog_obj "${CMAKE_BINARY_DIR}/${name}.o")

    if(PROG_FLOAT)
        set(compile_flags ${MICROOS_FLOAT_CFLAGS} ${PROG_COMPILE_OPTIONS})
    else()
        set(compile_flags ${MICROOS_PROGRAM_CFLAGS} ${PROG_COMPILE_OPTIONS})
    endif()
    # Shared: PIC, no PLT (GOT/ABS64 relocs only, D3).
    list(REMOVE_ITEM compile_flags -fno-pic -fno-pie)
    list(APPEND compile_flags -fPIC -fno-plt)

    set(include_flags
        -I "${MICROOS_KERNEL_INCLUDE}"
        -I "${MICROOS_PROGRAM_DIR}"
        -I "${MICROOS_LIBC_USER_DIR}/include"
    )

    add_custom_command(
        OUTPUT "${start_obj}"
        COMMAND ${CMAKE_C_COMPILER} ${compile_flags} ${include_flags}
                -o "${start_obj}" -c "${start_src}"
        DEPENDS "${start_src}" ${MICROOS_LIBC_USER_HEADERS}
        COMMENT "compiling start.c for /bin/${name} (MOX2)"
        VERBATIM
    )

    add_custom_command(
        OUTPUT "${prog_obj}"
        COMMAND ${CMAKE_C_COMPILER} ${compile_flags} ${include_flags}
                -o "${prog_obj}" -c "${source}"
        DEPENDS "${source}" ${MICROOS_LIBC_USER_HEADERS} "${MICROOS_PROGRAM_DIR}/prog.h"
        COMMENT "compiling /bin/${name} (MOX2)"
        VERBATIM
    )

    add_custom_command(
        OUTPUT "${image}"
        COMMAND ${CMAKE_C_COMPILER} -nostdlib -no-pie
                -Wl,--build-id=none -Wl,--no-check-sections
                -Wl,-z,noseparate-code -Wl,-z,nocopyreloc
                -Wl,-e,_start -Wl,--defsym=__image_text=0x10000050
                -T "${MICROOS_PROGRAM_DIR}/program.ld"
                -o "${elf}" "${prog_obj}" "${start_obj}" "${LIBC_MOX_SO}"
        COMMAND ${CMAKE_COMMAND} -E env OBJCOPY=${CMAKE_OBJCOPY} OBJDUMP=${CMAKE_OBJDUMP} NM=${CMAKE_NM}
                python3 "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/mkprog_mox2.py"
                --elf "${elf}" --out "${image}"
                --arch x86-64 --abi 1 --dynamic
                --base ${MICROOS_PROGRAM_BASE} --entry _start
        DEPENDS "${prog_obj}" "${start_obj}" "${LIBC_MOX_SO}"
                "${MICROOS_PROGRAM_DIR}/program.ld" "${MICROOS_LINK_PROGRAM}"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/mkprog_mox2.py"
        COMMENT "linking MOX2 image of /bin/${name}"
        VERBATIM
    )

    set(MICROOS_PROGRAM_IMAGES ${MICROOS_PROGRAM_IMAGES} "${image}" PARENT_SCOPE)
endfunction()
