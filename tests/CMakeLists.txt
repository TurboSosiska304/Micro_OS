# Micro OS — host unit tests.
#
# Enabled only for the host build; on the ESP32 target the tests are not
# compiled into the firmware.

if(NOT ESP_PLATFORM)
    set(MICRO_OS_TEST_CASES
        cases/test_version.c
        cases/test_gpu_intel.c
        cases/test_gpu_intel_ggtt.c
        cases/test_gpu_intel_soft.c
        cases/test_gpu_intel_fb.c
        cases/test_gpu_intel_dpll_ddi.c
        cases/test_gpu_intel_power.c
        cases/test_gpu_intel_vbt.c
        cases/test_gpu_ring.c
        cases/test_board.c
        cases/test_log.c
        cases/test_logfile.c
        cases/test_ansi.c
        cases/test_port.c
        cases/test_port_dma.c
        cases/test_blockdev.c
        cases/test_blockdev_cache.c
        cases/test_blockdev_sync_lock.c
        cases/test_blockdev_fault.c
        cases/test_blockdev_view.c
        cases/test_root.c
        cases/test_volume.c
        cases/test_install.c
        cases/test_install_fs.c
        cases/test_power.c
        cases/test_render.c
        cases/test_boot.c
        cases/test_kmod.c
        cases/test_kmm.c
        cases/test_exec.c
        cases/test_fuzz.c
        cases/test_mfs.c
        cases/test_mfs_format.c
        cases/test_mfs_journal.c
        cases/test_mfs_fault.c
        cases/test_mfs_persistence.c
        cases/test_persist.c
        cases/test_mfs_repair.c
        cases/test_mfs_many.c
        cases/test_mfs_chain.c
        cases/test_mfs_big.c
        cases/test_mkfs_image.c
        cases/test_vfs.c
        cases/test_ramfs.c
        cases/test_fs_fat.c
        cases/test_fs_ext2.c
        cases/test_sysfs.c
        cases/test_ui.c
        cases/test_ui_windows.c
        cases/test_ui_palette.c
        cases/test_ui_term.c
        cases/test_ui_wm.c
        cases/test_wm_coalesce.c
        cases/test_fb_ops.c
        cases/test_fb_parity.c
        cases/test_input_debounce.c
        cases/test_input_hid.c
        cases/test_ps2.c
        cases/test_ps2_mouse.c
        cases/test_acpi_fadt.c
        cases/test_xhci_portsc.c
        cases/test_bt_hci.c
        cases/test_gpu_amd.c
        cases/test_battery_soc.c
        cases/test_fb_draw.c
        cases/test_rtc.c
        cases/test_ir_nec.c
        cases/test_sound_detect.c
        cases/test_console.c
        cases/test_telnet.c
        cases/test_text_wrap.c
        cases/test_tty.c
        cases/test_ksys.c
        cases/test_ksys_process.c
        cases/test_users.c
        cases/test_session.c
        cases/test_libc.c
        cases/test_kshell.c
        cases/test_kshell_pipe.c
        cases/test_kshell_jobs.c
        cases/test_initd.c
        cases/test_config.c
        cases/test_settings.c
        cases/test_timezone.c
        cases/test_task.c
        cases/test_guard.c
        cases/test_mm.c
        cases/test_sched.c
        cases/test_sched_queue.c
        cases/test_smp.c
        cases/test_wait.c
        cases/test_idle.c
        cases/test_sign.c
        cases/test_progs.c
        cases/test_zlib.c
        cases/test_pcre2.c
        cases/test_lua.c
        cases/test_zstd.c
        cases/test_awk.c
        cases/test_userland_float.c
        cases/test_bc.c
        cases/test_file.c
        cases/test_sqlite.c
        cases/test_gfx3d.c
        cases/test_gfx3d_raster.c
        cases/test_gfx3d_texture.c
        cases/test_gfx3d_bench.c
    )

    # The tests of a component that a build leaves out are left out with it:
    # they name the sources and the commands that are not in the image
    # (ADR 0010, make test-minimal). The test of the network covers every
    # protocol at once, so it needs the whole component: a build that turns
    # one client off keeps the component and loses that case, not the build.
    if(MICRO_OS_NET AND MICRO_OS_NET_HTTP AND MICRO_OS_NET_HTTP_SERVER
       AND MICRO_OS_NET_NTP AND MICRO_OS_NET_MQTT)
        list(APPEND MICRO_OS_TEST_CASES cases/test_net.c)
    endif()
    # The client of DHCP is a protocol of its own and needs no socket of the
    # host: its server is the script of tests/cases/test_dhcp.c.
    if(MICRO_OS_NET)
        list(APPEND MICRO_OS_TEST_CASES cases/test_dhcp.c)
    endif()
    if(MICRO_OS_NET AND MICRO_OS_NET_HTTP)
        list(APPEND MICRO_OS_TEST_CASES cases/test_pkg.c)
    endif()
    if(MICRO_OS_NET AND MICRO_OS_NET_HTTP_SERVER)
        list(APPEND MICRO_OS_TEST_CASES cases/test_httpd.c)
    endif()
    if(MICRO_OS_NET AND MICRO_OS_NET_HTTP)
        list(APPEND MICRO_OS_TEST_CASES cases/test_http_keepalive.c)
    endif()
    if(MICRO_OS_NET AND MICRO_OS_NET_HTTP)
        list(APPEND MICRO_OS_TEST_CASES cases/test_ota.c)
    endif()
    if(MICRO_OS_TLS AND MICRO_OS_NET)
        list(APPEND MICRO_OS_TEST_CASES cases/test_tls.c)
    endif()
    # The cases of the Intel 8265 probe read the headers of the WiFi component
    # and link the probe itself, so they belong to the build of the feature:
    # the subset with MICRO_OS_WIFI=OFF is the kernel without the WiFi, and it
    # must build without the headers of a feature it does not carry.
    if(MICRO_OS_WIFI)
        list(APPEND MICRO_OS_TEST_CASES cases/test_wifi.c)
        list(APPEND MICRO_OS_TEST_CASES
            cases/test_wifi_8265_fw.c
            cases/test_wifi_8265_fw_file.c
            cases/test_wifi_8265_regs.c
            cases/test_wifi_8265_power.c
            cases/test_wifi_8265_attach.c
            cases/test_wifi_8265_virtual.c
            cases/test_wifi_8265_trace.c
        )
    endif()

    add_executable(microos_tests
        src/main.c
        src/blockdev_fault.c
        framework/ktest.c
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/src/bt_hci.c"
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/src/gpu_intel.c"
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/src/gpu_intel_ddi.c"
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/src/gpu_intel_dpll.c"
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/src/gpu_intel_fb.c"
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/src/gpu_intel_ggtt.c"
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/src/gpu_intel_panel.c"
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/src/gpu_intel_power.c"
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/src/gpu_intel_soft.c"
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/src/gpu_intel_vbt.c"
        ${MICRO_OS_TEST_CASES}
    )

    # The Intel and WiFi cases link the real probes against PCI/MMIO stubs,
    # so their shared result contracts and register facts are exercised. The
    # test-only clock seam keeps the production port clock unchanged.
    set_source_files_properties(
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/src/gpu_intel.c"
        PROPERTIES COMPILE_DEFINITIONS MICRO_OS_HOST_TEST=1
    )

    if(MICRO_OS_WIFI)
        target_sources(microos_tests PRIVATE
            "${CMAKE_SOURCE_DIR}/ports/port_x86_64/src/wifi_8265.c")
        set_source_files_properties(
            "${CMAKE_SOURCE_DIR}/ports/port_x86_64/src/wifi_8265.c"
            PROPERTIES COMPILE_DEFINITIONS MICRO_OS_HOST_TEST=1
        )
    endif()

    set(MICROOS_ZLIB_DIR "${CMAKE_SOURCE_DIR}/third_party/zlib")
    set(MICROOS_ZSTD_DIR "${CMAKE_SOURCE_DIR}/third_party/zstd")
    set(MICROOS_LUA_DIR "${CMAKE_SOURCE_DIR}/third_party/lua")
    set(MICROOS_SQLITE_DIR "${CMAKE_SOURCE_DIR}/third_party/sqlite")
    set(MICROOS_BC_DIR "${CMAKE_SOURCE_DIR}/third_party/bc")

    # The tests are a host program of the release build, not a part of the
    # shipment: a `snprintf` of a temporary path that the optimiser cannot
    # bound is a test whose assertion sees the truncation, and the four
    # diagnostics of GCC at -O2 that read every such path as a defect would
    # stop the build of the bundle over a file that names a temporary. The
    # product keeps all of them.
    # The fault bus is a test instrument, never a production block-device API.
    target_compile_definitions(microos_tests PRIVATE K_BLOCKDEV_TEST=1)

    target_compile_options(microos_tests PRIVATE
        -Wno-format-truncation
        -Wno-stringop-truncation
        -Wno-stringop-overflow
        -Wno-array-bounds
        -Wno-restrict
    )

    target_include_directories(microos_tests PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/include"
        "${CMAKE_CURRENT_LIST_DIR}/framework"
        # The debounce of the buttons lives with the drivers, which are
        # ESP32 only, but the file itself has no hardware in it - so the
        # tests compile it directly and replay the samples through it.
        # The parser of telnet is the same story.
        "${CMAKE_SOURCE_DIR}/components/drivers/include"
        "${CMAKE_SOURCE_DIR}/components/telnet/include"
        "${CMAKE_SOURCE_DIR}/components/graphics/include"
        "${CMAKE_SOURCE_DIR}/components/fs_fat32/include"
        "${CMAKE_SOURCE_DIR}/components/fs_ext2/include"
        "${CMAKE_SOURCE_DIR}/components/ramfs/include"
        # The verifier of ADR 0020 and its two primitives: the boot loader and
        # the tool compile the same files, and the test is the third caller.
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/loader"
        # PORTSC decoding has no MMIO and is shared by the driver and its test.
        # Pure GPU ID tables and probe headers for host unit tests.
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/include"
        # The directory of the `progs` partition (ADR 0022): read by the port
        # of the board and by the test, written by tools/progs_image.py.
        "${CMAKE_SOURCE_DIR}/components/port_esp32/include"
        # zlib and the headers of its port (the two allocation hooks).
        "${MICROOS_ZLIB_DIR}"
        "${MICROOS_ZLIB_DIR}/port"
        # The headers of Lua. The host build keeps the default configuration
        # of the release: the port layer of the machine
        # (`third_party/lua/port/luaconf_port.h`) is for the guest, where
        # there is no shell and no temporary name.
        "${MICROOS_LUA_DIR}"
        # The headers of zstd, and the port header of the build (the C path of
        # the Huffman decoder, no trace, no legacy frames), which is the same
        # for the two machines.
        "${MICROOS_ZSTD_DIR}/lib"
        "${MICROOS_ZSTD_DIR}/port"
        # SQLite and the headers of its port.
        "${MICROOS_SQLITE_DIR}"
        "${MICROOS_SQLITE_DIR}/port"
    )

    # zlib is the first third-party library of the tree, and the host test is
    # its second build: the same sources with the headers of the host and the
    # port layer of `third_party/zlib/port` for the two allocation hooks. The
    # guest build (the static archive of `ports/port_x86_64`) is checked by
    # `make x86-smoke`, which runs /bin/zcat on a .gz of MicroFS.
    # Lua is the second ported library. The whole core of the release is
    # compiled for the host - the lexer, the parser, the code generator, the
    # virtual machine and the standard libraries - and the test runs chunks
    # through it. `lua.c` and `luac.c` are the two programs of the release
    # and not a part of the library.
    set(MICROOS_LUA_SOURCES
        "${MICROOS_LUA_DIR}/lapi.c"
        "${MICROOS_LUA_DIR}/lauxlib.c"
        "${MICROOS_LUA_DIR}/lbaselib.c"
        "${MICROOS_LUA_DIR}/lcode.c"
        "${MICROOS_LUA_DIR}/lcorolib.c"
        "${MICROOS_LUA_DIR}/lctype.c"
        "${MICROOS_LUA_DIR}/ldblib.c"
        "${MICROOS_LUA_DIR}/ldebug.c"
        "${MICROOS_LUA_DIR}/ldo.c"
        "${MICROOS_LUA_DIR}/ldump.c"
        "${MICROOS_LUA_DIR}/lfunc.c"
        "${MICROOS_LUA_DIR}/lgc.c"
        "${MICROOS_LUA_DIR}/linit.c"
        "${MICROOS_LUA_DIR}/liolib.c"
        "${MICROOS_LUA_DIR}/llex.c"
        "${MICROOS_LUA_DIR}/lmathlib.c"
        "${MICROOS_LUA_DIR}/lmem.c"
        "${MICROOS_LUA_DIR}/loadlib.c"
        "${MICROOS_LUA_DIR}/lobject.c"
        "${MICROOS_LUA_DIR}/lopcodes.c"
        "${MICROOS_LUA_DIR}/loslib.c"
        "${MICROOS_LUA_DIR}/lparser.c"
        "${MICROOS_LUA_DIR}/lstate.c"
        "${MICROOS_LUA_DIR}/lstring.c"
        "${MICROOS_LUA_DIR}/lstrlib.c"
        "${MICROOS_LUA_DIR}/ltable.c"
        "${MICROOS_LUA_DIR}/ltablib.c"
        "${MICROOS_LUA_DIR}/ltm.c"
        "${MICROOS_LUA_DIR}/lundump.c"
        "${MICROOS_LUA_DIR}/lutf8lib.c"
        "${MICROOS_LUA_DIR}/lvm.c"
        "${MICROOS_LUA_DIR}/lzio.c"
    )
    set_source_files_properties(${MICROOS_LUA_SOURCES}
        PROPERTIES COMPILE_OPTIONS "-Wno-sign-compare;-Wno-unused-parameter")

    # awk is the third program of somebody else and the first that is an
    # interpreter with a grammar of its own. The test compiles the whole
    # release for the host - the lexer, the parser generated by byacc, the
    # regular expression engine and the evaluator - and calls the `main` of
    # the release as a function of the test process: the case runs it in a
    # child, so that the `exit` of a script and the `exit(2)` of a FATAL are
    # the answer of the case and not the end of the suite.
    #
    # The warnings are the ones upstream C answers in every build of the
    # release (a parameter of the table of the interpreter that is never read,
    # and the `unused` of nawk_convert); the vendored source is not edited.
    set(MICROOS_AWK_DIR "${CMAKE_SOURCE_DIR}/third_party/awk")
    set(MICROOS_AWK_SOURCES
        "${MICROOS_AWK_DIR}/awkgram.tab.c"
        "${MICROOS_AWK_DIR}/b.c"
        "${MICROOS_AWK_DIR}/lex.c"
        "${MICROOS_AWK_DIR}/lib.c"
        "${MICROOS_AWK_DIR}/main.c"
        "${MICROOS_AWK_DIR}/parse.c"
        "${MICROOS_AWK_DIR}/proctab.c"
        "${MICROOS_AWK_DIR}/run.c"
        "${MICROOS_AWK_DIR}/tran.c"
    )
    set_source_files_properties("${MICROOS_AWK_DIR}/main.c"
        PROPERTIES COMPILE_DEFINITIONS "main=awk_main")
    set_source_files_properties(${MICROOS_AWK_SOURCES}
        PROPERTIES COMPILE_OPTIONS
        "-Wno-unused-parameter;-Wno-unused-but-set-variable;-Wno-missing-prototypes;-Wno-shadow;-Wno-return-type")

    # The formatter of the guest, compiled for the host into a unit of its
    # own: the release of the test binary is linked against the C library of
    # the host, and `FILE` is not the same type in the two libraries. The
    # include directories are for this file only, so the rest of the binary
    # keeps the headers of the host.
    set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/cases/userland_float_shim.c"
        PROPERTIES COMPILE_OPTIONS
        "-I${CMAKE_SOURCE_DIR}/components/libc/user/include;-I${CMAKE_SOURCE_DIR}/components/kernel/include")

    set(MICROOS_ZLIB_SOURCES
        "${MICROOS_ZLIB_DIR}/adler32.c"
        "${MICROOS_ZLIB_DIR}/compress.c"
        "${MICROOS_ZLIB_DIR}/crc32.c"
        "${MICROOS_ZLIB_DIR}/deflate.c"
        "${MICROOS_ZLIB_DIR}/gzclose.c"
        "${MICROOS_ZLIB_DIR}/gzlib.c"
        "${MICROOS_ZLIB_DIR}/gzread.c"
        "${MICROOS_ZLIB_DIR}/gzwrite.c"
        "${MICROOS_ZLIB_DIR}/infback.c"
        "${MICROOS_ZLIB_DIR}/inffast.c"
        "${MICROOS_ZLIB_DIR}/inflate.c"
        "${MICROOS_ZLIB_DIR}/inftrees.c"
        "${MICROOS_ZLIB_DIR}/trees.c"
        "${MICROOS_ZLIB_DIR}/uncompr.c"
        "${MICROOS_ZLIB_DIR}/zutil.c"
    )
    set_source_files_properties(${MICROOS_ZLIB_SOURCES}
        PROPERTIES COMPILE_DEFINITIONS "MY_ZCALLOC=1;HAVE_UNISTD_H=1;HAVE_STDARG_H=1"
                   COMPILE_OPTIONS "-Wno-sign-compare")
    set_source_files_properties("${MICROOS_ZLIB_DIR}/port/zlib_os.c"
        PROPERTIES COMPILE_DEFINITIONS "MY_ZCALLOC=1")

    # PCRE2, the regular expression library of /bin/pcre2grep
    # (third_party/pcre2): the same sources and the same config.h as the
    # image of the program, compiled for the host so that the test and the
    # machine run one engine. The sources are third-party C: the warning
    # flags of this tree stay off them, as they do in the build of the
    # program.
    set(PCRE2_DIR "${CMAKE_SOURCE_DIR}/third_party/pcre2")
    set(PCRE2_TEST_SOURCES
        "${PCRE2_DIR}/src/pcre2_compile.c"
        "${PCRE2_DIR}/src/pcre2_config.c"
        "${PCRE2_DIR}/src/pcre2_context.c"
        "${PCRE2_DIR}/src/pcre2_convert.c"
        "${PCRE2_DIR}/src/pcre2_dfa_match.c"
        "${PCRE2_DIR}/src/pcre2_error.c"
        "${PCRE2_DIR}/src/pcre2_extuni.c"
        "${PCRE2_DIR}/src/pcre2_find_bracket.c"
        "${PCRE2_DIR}/src/pcre2_maketables.c"
        "${PCRE2_DIR}/src/pcre2_match.c"
        "${PCRE2_DIR}/src/pcre2_match_data.c"
        "${PCRE2_DIR}/src/pcre2_newline.c"
        "${PCRE2_DIR}/src/pcre2_ord2utf.c"
        "${PCRE2_DIR}/src/pcre2_pattern_info.c"
        "${PCRE2_DIR}/src/pcre2_script_run.c"
        "${PCRE2_DIR}/src/pcre2_serialize.c"
        "${PCRE2_DIR}/src/pcre2_string_utils.c"
        "${PCRE2_DIR}/src/pcre2_substitute.c"
        "${PCRE2_DIR}/src/pcre2_substring.c"
        "${PCRE2_DIR}/src/pcre2_tables.c"
        "${PCRE2_DIR}/src/pcre2_ucd.c"
        "${PCRE2_DIR}/src/pcre2_valid_utf.c"
        "${PCRE2_DIR}/src/pcre2_xclass.c"
        "${PCRE2_DIR}/pcre2_chartables.c"
        "${PCRE2_DIR}/pcre2_small.c"
    )
    target_sources(microos_tests PRIVATE ${PCRE2_TEST_SOURCES})
    target_include_directories(microos_tests PRIVATE "${PCRE2_DIR}" "${PCRE2_DIR}/src")
    set_source_files_properties(${PCRE2_TEST_SOURCES} PROPERTIES
        COMPILE_OPTIONS "-w;-DHAVE_CONFIG_H;-DPCRE2_CODE_UNIT_WIDTH=8")

    # --- bc and dc, the calculators of the third port ---------------------
    #
    # The release is one library and one `main`: `argv[0]` picks the engine.
    # The test compiles the same sources for the host and runs the command as
    # a process of the test machine (`cases/test_bc.c`), so the vector of the
    # arguments, the file of `-f`, descriptor 0 and the status are the ones
    # of a program of a Unix-like system. The host sees its own `fstat` and
    # `sigaction` (`BC_PORT_HOST`): the port layer of the machine answers
    # those two calls only in the image.
    set(MICROOS_BC_SOURCES
        "${MICROOS_BC_DIR}/src/args.c"
        "${MICROOS_BC_DIR}/src/bc.c"
        "${MICROOS_BC_DIR}/src/bc_lex.c"
        "${MICROOS_BC_DIR}/src/bc_parse.c"
        "${MICROOS_BC_DIR}/src/data.c"
        "${MICROOS_BC_DIR}/src/dc.c"
        "${MICROOS_BC_DIR}/src/dc_lex.c"
        "${MICROOS_BC_DIR}/src/dc_parse.c"
        "${MICROOS_BC_DIR}/src/file.c"
        "${MICROOS_BC_DIR}/src/lang.c"
        "${MICROOS_BC_DIR}/src/lex.c"
        "${MICROOS_BC_DIR}/src/main.c"
        "${MICROOS_BC_DIR}/src/num.c"
        "${MICROOS_BC_DIR}/src/opt.c"
        "${MICROOS_BC_DIR}/src/parse.c"
        "${MICROOS_BC_DIR}/src/program.c"
        "${MICROOS_BC_DIR}/src/rand.c"
        "${MICROOS_BC_DIR}/src/read.c"
        "${MICROOS_BC_DIR}/src/vector.c"
        "${MICROOS_BC_DIR}/src/vm.c"
        "${MICROOS_BC_DIR}/port/generated/bc_help.c"
        "${MICROOS_BC_DIR}/port/generated/dc_help.c"
        "${MICROOS_BC_DIR}/port/generated/lib.c"
        "${MICROOS_BC_DIR}/port/generated/lib2.c"
    )

    add_executable(microos_bc_host ${MICROOS_BC_SOURCES})
    target_include_directories(microos_bc_host PRIVATE
        "${MICROOS_BC_DIR}/include"
        "${MICROOS_BC_DIR}/port"
    )
    target_compile_definitions(microos_bc_host PRIVATE BC_PORT_HOST=1)
    target_compile_options(microos_bc_host PRIVATE
        "-include" "${MICROOS_BC_DIR}/port/bc_port.h"
        # Upstream C compiled with the warnings of this tree: the ones that
        # the release's own build does not ask for are turned off here.
        -Wno-sign-compare -Wno-unused-parameter -Wno-clobbered
        -Wno-missing-prototypes -Wno-strict-prototypes
        -Wno-discarded-qualifiers
        # The calculator is the program under test: the sanitizer of the test
        # binary is for the kernel, and a leak of the release at its exit (the
        # release frees its state only in a debug build) must not turn a good
        # answer of the calculator into a failure of the test.
        -fno-sanitize=all
    )
    target_link_options(microos_bc_host PRIVATE -fno-sanitize=all)
    set_target_properties(microos_bc_host PROPERTIES
        C_STANDARD 23
        C_EXTENSIONS ON
    )

    target_compile_definitions(microos_tests PRIVATE
        MICROOS_BC_HOST="$<TARGET_FILE:microos_bc_host>")
    add_dependencies(microos_tests microos_bc_host)

    # zstd is the third library of somebody else, and its host build is the
    # same list of sources as the guest build of `ports/port_x86_64`: the
    # library of the frame format, with the port header that turns the
    # assembly of the Huffman decoder, the trace and the legacy frames off.
    set(MICROOS_ZSTD_SOURCES
        "${MICROOS_ZSTD_DIR}/lib/common/debug.c"
        "${MICROOS_ZSTD_DIR}/lib/common/entropy_common.c"
        "${MICROOS_ZSTD_DIR}/lib/common/error_private.c"
        "${MICROOS_ZSTD_DIR}/lib/common/fse_decompress.c"
        "${MICROOS_ZSTD_DIR}/lib/common/pool.c"
        "${MICROOS_ZSTD_DIR}/lib/common/threading.c"
        "${MICROOS_ZSTD_DIR}/lib/common/xxhash.c"
        "${MICROOS_ZSTD_DIR}/lib/common/zstd_common.c"
        "${MICROOS_ZSTD_DIR}/lib/compress/fse_compress.c"
        "${MICROOS_ZSTD_DIR}/lib/compress/hist.c"
        "${MICROOS_ZSTD_DIR}/lib/compress/huf_compress.c"
        "${MICROOS_ZSTD_DIR}/lib/compress/zstd_compress.c"
        "${MICROOS_ZSTD_DIR}/lib/compress/zstd_compress_literals.c"
        "${MICROOS_ZSTD_DIR}/lib/compress/zstd_compress_sequences.c"
        "${MICROOS_ZSTD_DIR}/lib/compress/zstd_compress_superblock.c"
        "${MICROOS_ZSTD_DIR}/lib/compress/zstd_double_fast.c"
        "${MICROOS_ZSTD_DIR}/lib/compress/zstd_fast.c"
        "${MICROOS_ZSTD_DIR}/lib/compress/zstd_lazy.c"
        "${MICROOS_ZSTD_DIR}/lib/compress/zstd_ldm.c"
        "${MICROOS_ZSTD_DIR}/lib/compress/zstd_opt.c"
        "${MICROOS_ZSTD_DIR}/lib/compress/zstd_preSplit.c"
        "${MICROOS_ZSTD_DIR}/lib/decompress/huf_decompress.c"
        "${MICROOS_ZSTD_DIR}/lib/decompress/zstd_ddict.c"
        "${MICROOS_ZSTD_DIR}/lib/decompress/zstd_decompress.c"
        "${MICROOS_ZSTD_DIR}/lib/decompress/zstd_decompress_block.c"
    )
    set_source_files_properties(${MICROOS_ZSTD_SOURCES}
        PROPERTIES COMPILE_OPTIONS
        "-include;${MICROOS_ZSTD_DIR}/port/zstd_port.h;-Wno-sign-compare;-Wno-unused-but-set-variable"
        OBJECT_DEPENDS "${MICROOS_ZSTD_DIR}/port/zstd_port.h")


    # SQLite is the second third-party library of the tree and its host build
    # is the same source as the archive of the guest (third_party/sqlite): the
    # library with SQLITE_OS_OTHER=1 and the VFS of the port, whose calls here
    # are the libc of the host (SQLITE_PORT_HOST). The test of the case is
    # tests/cases/test_sqlite.c; the guest is /bin/sqlite3 of the smoke tests.
    set(MICROOS_SQLITE_SOURCES
        "${MICROOS_SQLITE_DIR}/sqlite3.c"
        "${MICROOS_SQLITE_DIR}/port/sqlite_vfs.c"
    )
    set_source_files_properties(${MICROOS_SQLITE_SOURCES}
        PROPERTIES COMPILE_DEFINITIONS
            "SQLITE_PORT_HOST=1;SQLITE_OS_OTHER=1;SQLITE_THREADSAFE=0;SQLITE_OMIT_LOAD_EXTENSION=1;SQLITE_OMIT_WAL=1;SQLITE_OMIT_DEPRECATED=1;SQLITE_DQS=0;SQLITE_TEMP_STORE=3;SQLITE_DEFAULT_JOURNAL_SIZE_LIMIT=1048576;SQLITE_DEFAULT_CACHE_SIZE=-256;SQLITE_DEFAULT_PAGE_SIZE=4096"
        COMPILE_OPTIONS
            "-Wno-sign-compare;-Wno-unused-parameter;-Wno-missing-field-initializers;-Wno-implicit-fallthrough;-Wno-undef"
    )

    target_sources(microos_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/components/drivers/src/input_debounce.c"
        "${CMAKE_SOURCE_DIR}/components/drivers/src/battery_soc.c"
        "${CMAKE_SOURCE_DIR}/components/drivers/src/fb_draw.c"
        "${CMAKE_SOURCE_DIR}/components/drivers/src/rtc_time.c"
        "${CMAKE_SOURCE_DIR}/components/drivers/src/ir_nec.c"
        "${CMAKE_SOURCE_DIR}/components/drivers/src/sound_detect.c"
        "${CMAKE_SOURCE_DIR}/components/telnet/src/telnet_proto.c"
        "${CMAKE_SOURCE_DIR}/components/graphics/src/text_wrap.c"
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/loader/sha256.c"
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/loader/ed25519.c"
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/loader/sign_image.c"
        "${CMAKE_SOURCE_DIR}/components/port_esp32/src/progs_format.c"
        ${MICROOS_ZLIB_SOURCES}
        "${MICROOS_ZLIB_DIR}/port/zlib_os.c"
        ${MICROOS_LUA_SOURCES}
        ${MICROOS_ZSTD_SOURCES}
        ${MICROOS_AWK_SOURCES}
        "${CMAKE_CURRENT_LIST_DIR}/cases/userland_float_shim.c"
        ${MICROOS_SQLITE_SOURCES}
    )

    # --- file and libmagic (third_party/file) -----------------------------
    #
    # The library is the same source as the guest archive, compiled for the
    # host with the port layer of the directory: the test is the second build
    # of the port and covers the values of the format, not the door of the
    # system call.
    include("${CMAKE_SOURCE_DIR}/cmake/libmagic.cmake")
    # `_GNU_SOURCE` because libmagic uses `strcasestr`, which glibc hides
    # behind it: without the define the host build sees an implicit
    # declaration, a pointer compared with an int, and -Werror stops there.
    # The guest build reads the library of the program, where the name is
    # declared; the host build reads the library of the system.
    set_source_files_properties(${MICROOS_FILE_SOURCES}
        PROPERTIES COMPILE_DEFINITIONS "HAVE_CONFIG_H=1;_GNU_SOURCE"
                   COMPILE_OPTIONS "${MICROOS_FILE_WARNINGS}")

    # The database is made by the library itself, as in the guest build: the
    # tool compiles the text the script chose, and the two levels of the port
    # are two files of the build (`magic` and `magic.mgc` beside it).
    set(MICROOS_TEST_MAGIC "${CMAKE_BINARY_DIR}/magic")
    set(MICROOS_TEST_MAGIC_MGC "${CMAKE_BINARY_DIR}/magic.mgc")
    set(MICROOS_TEST_MAGIC_TEXT "${CMAKE_BINARY_DIR}/magic-text")

    add_executable(microos_magic_compile
        ${MICROOS_FILE_SOURCES}
        "${MICROOS_FILE_DIR}/port/magic_compile.c"
    )
    target_include_directories(microos_magic_compile PRIVATE
        "${MICROOS_FILE_DIR}/src" "${MICROOS_FILE_DIR}/port")
    target_compile_definitions(microos_magic_compile PRIVATE HAVE_CONFIG_H=1 _GNU_SOURCE)
    target_compile_options(microos_magic_compile PRIVATE ${MICROOS_FILE_WARNINGS})

    add_custom_command(
        OUTPUT "${MICROOS_TEST_MAGIC}"
        COMMAND ${CMAKE_COMMAND} -E env python3
                "${MICROOS_MAGIC_SUBSET}"
                --config "${MICROOS_MAGIC_CONFIG}"
                --out "${MICROOS_TEST_MAGIC}"
        DEPENDS "${MICROOS_MAGIC_SUBSET}" "${MICROOS_MAGIC_CONFIG}"
                "${MICROOS_FILE_DIR}/magic/microos.magic"
        COMMENT "choosing the subset of the magic database of file"
        VERBATIM
    )
    add_custom_command(
        OUTPUT "${MICROOS_TEST_MAGIC_MGC}"
        COMMAND "$<TARGET_FILE:microos_magic_compile>" -C magic
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
        DEPENDS microos_magic_compile "${MICROOS_TEST_MAGIC}"
        COMMENT "compiling the magic database of the test"
        VERBATIM
    )
    add_custom_command(
        OUTPUT "${MICROOS_TEST_MAGIC_TEXT}"
        COMMAND ${CMAKE_COMMAND} -E copy "${MICROOS_TEST_MAGIC}" "${MICROOS_TEST_MAGIC_TEXT}"
        DEPENDS "${MICROOS_TEST_MAGIC}"
        COMMENT "the text of the magic database, without a .mgc beside it"
        VERBATIM
    )
    add_custom_target(microos_magic_database ALL
        DEPENDS "${MICROOS_TEST_MAGIC_MGC}" "${MICROOS_TEST_MAGIC_TEXT}")
    add_dependencies(microos_tests microos_magic_database)

    # The library of the host test is a target of its own and not a list of
    # sources of the test binary: `file.h` reads the configuration of its port
    # with `#include <config.h>`, and the two other ported libraries of the
    # test (PCRE2 is one) carry a `config.h` of the same name. A target has
    # its own include path first, so the library of `file` reads its own file.
    add_library(microos_test_file STATIC ${MICROOS_FILE_SOURCES})
    target_include_directories(microos_test_file PRIVATE
        "${MICROOS_FILE_DIR}/src" "${MICROOS_FILE_DIR}/port")
    target_compile_definitions(microos_test_file PRIVATE HAVE_CONFIG_H=1)
    target_compile_options(microos_test_file PRIVATE ${MICROOS_FILE_WARNINGS})
    target_link_libraries(microos_tests PRIVATE microos_test_file)

    # The test includes the internal header of the library (file.h), and its
    # `#if HAVE_...` of a name the port does not set is the shape of the
    # release: the warning of this tree for that (-Wundef) is off here.
    set_source_files_properties(cases/test_file.c
        PROPERTIES COMPILE_DEFINITIONS "HAVE_CONFIG_H=1"
                   COMPILE_OPTIONS "-Wno-undef")
    target_include_directories(microos_tests PRIVATE
        "${MICROOS_FILE_DIR}/src" "${MICROOS_FILE_DIR}/port")
    target_compile_definitions(microos_tests PRIVATE
        MICROOS_TEST_MAGIC="${MICROOS_TEST_MAGIC}"
        MICROOS_TEST_MAGIC_TEXT="${MICROOS_TEST_MAGIC_TEXT}")

    # The FAT reader comes from the component when the host build links it
    # (the default, ADR 0009). A build that turns it off still compiles the
    # sources into the test binary: the tests are the place where the reader
    # is covered, whatever an image links.
    if(NOT MICRO_OS_FS_FAT32)
        target_sources(microos_tests PRIVATE
            "${CMAKE_SOURCE_DIR}/components/fs_fat32/src/fat_core.c"
            "${CMAKE_SOURCE_DIR}/components/fs_fat32/src/fat_dir.c"
            "${CMAKE_SOURCE_DIR}/components/fs_fat32/src/fat_check.c"
            "${CMAKE_SOURCE_DIR}/components/fs_fat32/src/fat_vfs.c"
        )
    endif()

    # The ext2 filesystem is linked by the host build by default, and a
    # build that turns the option off (make test-minimal) still compiles the
    # sources into the test binary, so every path of it is covered whatever
    # an image links (ADR 0019).
    if(NOT MICRO_OS_FS_EXT2)
        target_sources(microos_tests PRIVATE
            "${CMAKE_SOURCE_DIR}/components/fs_ext2/src/ext2_format.c"
            "${CMAKE_SOURCE_DIR}/components/fs_ext2/src/ext2_core.c"
            "${CMAKE_SOURCE_DIR}/components/fs_ext2/src/ext2_dir.c"
            "${CMAKE_SOURCE_DIR}/components/fs_ext2/src/ext2_write.c"
            "${CMAKE_SOURCE_DIR}/components/fs_ext2/src/ext2_check.c"
            "${CMAKE_SOURCE_DIR}/components/fs_ext2/src/ext2_vfs.c"
        )
    endif()

    # The ramfs is the /tmp of a read-only root; the test compiles it in
    # when the image leaves it out, the same way the other filesystems do.
    if(NOT MICRO_OS_FS_RAMFS)
        target_sources(microos_tests PRIVATE
            "${CMAKE_SOURCE_DIR}/components/ramfs/src/ramfs_vfs.c"
        )
    endif()

    # The PS/2 mouse decoder is x86-only and lives in ports/port_x86_64; the
    # host test build still compiles it so test_ps2_mouse keeps its symbols.
    target_sources(microos_kernel PRIVATE
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/src/input_ps2_mouse.c"
    )

    # The FADT parser is pure (no hardware) and lives in the x86-64 port;
    # the host test compiles it directly so test_acpi_fadt keeps its symbol.
    target_sources(microos_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/ports/port_x86_64/src/acpi_fadt.c"
    )

    set(MICRO_OS_TEST_LIBS
        mkfs_mfs_image
        microos_kernel
        microos_board
        microos_kshell
        microos_init
        microos_config
        microos_settings
        microos_mfs
        microos_procfs
        microos_devfs
        microos_libc
        microos_ui
        microos_gfx3d
        microos_port_host
    )

    if(MICRO_OS_NET)
        # The network comes after the port that resolves its names, and the
        # entropy of the TLS layer is a function of the port: the archive is
        # scanned from left to right, so the port is named again after the
        # object that asks for net_tls_platform_entropy().
        list(APPEND MICRO_OS_TEST_LIBS microos_net microos_port_host)
    endif()
    if(MICRO_OS_NET AND MICRO_OS_NET_HTTP)
        list(APPEND MICRO_OS_TEST_LIBS microos_pkg)
    endif()
    if(MICRO_OS_WIFI)
        list(APPEND MICRO_OS_TEST_LIBS microos_wifi)
    endif()
    if(MICRO_OS_FS_EXT2)
        list(APPEND MICRO_OS_TEST_LIBS microos_fs_ext2)
    endif()
    if(MICRO_OS_FS_RAMFS)
        list(APPEND MICRO_OS_TEST_LIBS microos_ramfs)
    endif()

    # The math of the host: the core of Lua calls the functions of the C
    # library of the release (pow, fmod, floor, ...) and the host keeps them
    # in libm, which the linker does not take by itself.
    target_link_libraries(microos_tests PRIVATE ${MICRO_OS_TEST_LIBS} m)

    # The race detector of this toolchain crashes on any `longjmp` after a
    # `setjmp` ("can't find longjmp buf"), and a ten-line C program reproduces
    # it: the library of the runner and the C library of the machine do not
    # agree about the buffer. The error path of Lua is a long jump, so the one
    # case that takes it is left out of the build under the detector; the
    # other cases of the port and every case of the kernel still run.
    if(MICRO_OS_SANITIZE_THREAD)
        target_compile_definitions(microos_tests PRIVATE MICROOS_TSAN=1)
    endif()

# The corpus of the tests: a fixed set of numbers with the boundary values,
# the recorded ABI of the release (tests/corpus/abi.txt) and the MOX1 image
# that 1.0 froze (tests/corpus/mox1).
target_compile_definitions(microos_tests PRIVATE
    KTEST_CORPUS="${CMAKE_SOURCE_DIR}/tests/corpus/vectors.txt"
    KTEST_ABI_GOLDEN="${CMAKE_SOURCE_DIR}/tests/corpus/abi.txt"
    KTEST_MOX_FIXTURE="${CMAKE_SOURCE_DIR}/tests/corpus/mox1/frozen-x86_64.hex"
    KTEST_GFX3D_CORPUS="${CMAKE_SOURCE_DIR}/tests/corpus/gfx3d/math.txt"
    KTEST_GFX3D_RASTER_DIR="${CMAKE_SOURCE_DIR}/tests/corpus/gfx3d"
    KTEST_VBT="${CMAKE_SOURCE_DIR}/tests/corpus/i915_vbt.bin"
    KTEST_OPREGION="${CMAKE_SOURCE_DIR}/tests/corpus/i915_opregion.bin"
    WIFI_FW_8265_PATH="${CMAKE_SOURCE_DIR}/tools/firmware/iwlwifi-8265/iwlwifi-8265-36.ucode"
)

    # --- the library of a program, the pure part --------------------------
    #
    # The functions of `components/libc/user` that have no door under them
    # (the classes, the strings, the pattern of a name, the options, the
    # regular expressions, the one user and the decimal order of sbase) are
    # compiled for the host with the headers of a program. The binary is a
    # test of its own: the include path of a program would shadow <stdio.h>
    # and <string.h> of the other tests.
    set(MICROOS_USERLAND_TESTS
        cases/test_userland.c
        cases/userland_door_shim.c
        src/userland_main.c
        framework/ktest.c
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/ctype.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/string_ext.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/fnmatch.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/getopt.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/regex.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/libgen.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/pwd.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/errno.c"
        "${CMAKE_SOURCE_DIR}/third_party/sbase/port/numcmp.c"
    )

    add_executable(microos_userland_tests ${MICROOS_USERLAND_TESTS})
    target_include_directories(microos_userland_tests PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/framework"
        "${CMAKE_CURRENT_LIST_DIR}/include"
        "${CMAKE_SOURCE_DIR}/components/libc/user/include"
        "${CMAKE_SOURCE_DIR}/components/kernel/include"
        "${CMAKE_SOURCE_DIR}/third_party/sbase/port"
    )
    target_compile_options(microos_userland_tests PRIVATE -Wall -Wextra -Werror -Wno-nonnull-compare)
    add_test(NAME userland COMMAND microos_userland_tests)
    set_tests_properties(userland PROPERTIES TIMEOUT 60)

    # --- the POSIX edge of the library of a program ------------------------
    #
    # The environment, the canonical name of a path, the reverse of strftime,
    # the long options, the reader of a format and the names of a pattern. The
    # functions of a path and of a directory ask the door of the system calls,
    # and `libc_user_door_shim.c` answers it from a tree of the fixture; the
    # stream of the scanner is a text the test primes. The binary is a test of
    # its own for the same reason `userland` is: the include path is the one
    # of a program. The arena of the program is not linked: `malloc` of the
    # host answers, so the reader of a format and the walk of a pattern are
    # tested with the allocator of the process, and the arena has its own
    # test in `make test`.
    set(MICROOS_LIBC_USER_TESTS
        cases/test_libc_user.c
        cases/libc_user_door_shim.c
        src/libc_user_main.c
        framework/ktest.c
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/ctype.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/string.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/string_ext.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/strdup.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/fnmatch.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/getopt.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/env.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/realpath.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/strptime.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/glob.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/sscanf.c"
        # The words of a command: the reader of the line of `popen` and
        # `system` (src/words.c) has no door under it and is checked here; the
        # two calls themselves are the gate of `make ports-smoke`.
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/words.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/stdlib.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/path.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/stat.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/dirent.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/time.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/errno.c"
    )

    add_executable(microos_libc_user_tests ${MICROOS_LIBC_USER_TESTS})
    target_include_directories(microos_libc_user_tests PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/framework"
        "${CMAKE_CURRENT_LIST_DIR}/include"
        "${CMAKE_SOURCE_DIR}/components/libc/user/include"
        "${CMAKE_SOURCE_DIR}/components/kernel/include"
    )

    # The allocator of a program: malloc.c is compiled for the host with the
    # door of the shim behind it (its `brk` is a block of the bss), in a binary
    # of its own - the library defines malloc, calloc, realloc and free, and
    # linking it into the tests above would answer the allocator of the host.
    set(MICROOS_HEAP_TESTS
        cases/test_heap.c
        cases/userland_door_shim.c
        src/heap_main.c
        framework/ktest.c
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/malloc.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/errno.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/string.c"
    )

    add_executable(microos_heap_tests ${MICROOS_HEAP_TESTS})
    target_include_directories(microos_heap_tests PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/framework"
        "${CMAKE_CURRENT_LIST_DIR}/include"
        "${CMAKE_SOURCE_DIR}/components/libc/user/include"
        "${CMAKE_SOURCE_DIR}/components/kernel/include"
    )
    # The library of a program is compiled for a machine with no C library
    # of its own (`-ffreestanding`), and the host build has to agree with it:
    # a compiler that knows `memset` by name rewrites a loop that clears a
    # block into a call of the function being defined, which at `-O3` is a
    # jump to itself. `-fno-builtin` is the part of the freestanding build
    # that matters here; the names of the reader of a format are among the
    # builtins it turns off, which is what the test of a NULL wants.
    target_compile_options(microos_libc_user_tests PRIVATE
        -Wall -Wextra -Werror -Wno-nonnull-compare -Wno-missing-prototypes
        -fno-builtin)
    # The reader of a format takes `%f` in a build with the numbers of a
    # point; the host has the units of the machine and needs no flag for them.
    target_compile_definitions(microos_libc_user_tests PRIVATE ULIBC_WITH_FLOAT=1)
    if(MICRO_OS_SANITIZE_THREAD)
        # A fork under the race detector of this toolchain is a process with
        # the threads of the runtime copied into it; the case of the child is
        # left out, as the long jump of Lua is above.
        target_compile_definitions(microos_libc_user_tests PRIVATE MICROOS_TSAN=1)
    endif()
    add_test(NAME libc_user COMMAND microos_libc_user_tests)
    set_tests_properties(libc_user PROPERTIES TIMEOUT 60)
    target_compile_options(microos_heap_tests PRIVATE -Wall -Wextra -Werror)
    # The guest sources of this binary are compiled the way a program of the
    # machine compiles them: `-ffreestanding`, without the builtins. A release
    # build with them on folded the byte loop of `memset` into a call to
    # `memset` itself (an infinite loop in a debugger) and the body of
    # `calloc` into a jump to `calloc`; the allocator and the strings of a
    # program cannot be the builtins of the host compiler that names them.
    set_source_files_properties(
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/malloc.c"
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/string.c"
        PROPERTIES COMPILE_OPTIONS
        "-ffreestanding;-fno-builtin-malloc;-fno-builtin-calloc;-fno-builtin-realloc;-fno-builtin-free")
    set_source_files_properties(
        "${CMAKE_CURRENT_LIST_DIR}/cases/test_heap.c"
        PROPERTIES COMPILE_OPTIONS
        "-fno-builtin-malloc;-fno-builtin-calloc;-fno-builtin-realloc;-fno-builtin-free")
    set_source_files_properties(
        "${CMAKE_SOURCE_DIR}/components/libc/user/src/string.c"
        PROPERTIES COMPILE_OPTIONS
        "-ffreestanding;-fno-builtin-memcpy;-fno-builtin-memset;-fno-builtin-memmove;-fno-builtin-memcmp;-fno-builtin-strlen")
    # This binary defines malloc, calloc, realloc and free - that is what it
    # tests - and the sanitizer of the address of a build owns those names.
    # The two cannot be one process: the runtime of the sanitizer would hand
    # its own blocks to the `free` of the arena. The test is therefore built
    # without the sanitizer, and the rest of the tests carry it.
    target_compile_options(microos_heap_tests PRIVATE -fno-sanitize=all)
    target_link_options(microos_heap_tests PRIVATE -fno-sanitize=all)
    # Host test binaries: they and the third-party code they compile use
    # POSIX interfaces, so they opt into gnu23 on their own targets.
    set_target_properties(
        microos_tests microos_test_file microos_userland_tests
        microos_libc_user_tests microos_heap_tests
        PROPERTIES C_STANDARD 23 C_EXTENSIONS ON
    )
    if(TARGET microos_magic_compile)
        set_target_properties(microos_magic_compile PROPERTIES
            C_STANDARD 23 C_EXTENSIONS ON)
    endif()

    add_test(NAME heap COMMAND microos_heap_tests)
    set_tests_properties(heap PROPERTIES TIMEOUT 60)

    # A test that hangs is a test that failed: the panic of the kernel
    # stops the process of the host, and anything else is a hang that has
    # to be reported, not waited for.
    add_test(NAME unit COMMAND microos_tests)
    # The instrumented two-core suite is about four times slower than the
    # plain one; keep the same budget as the guard in tests/src/main.c so a
    # slow runner is not reported as a hang before the suite can finish.
    if(MICRO_OS_SANITIZE_THREAD)
        set_tests_properties(unit PROPERTIES TIMEOUT 300)
    else()
        set_tests_properties(unit PROPERTIES TIMEOUT 120)
    endif()

    # The kernel of two cores (ADR 0012): the host port takes the number of
    # cores of the run from the environment, exactly as it does for the
    # simulator and the soak - so the build with KERNEL_SMP on runs the tests
    # on two cores without a second binary. One core is the default of the
    # plain build, and its tests are the tests of 1.0.
    if(KERNEL_SMP)
        set_tests_properties(unit PROPERTIES ENVIRONMENT "MICRO_OS_CPUS=2")
    endif()

    # The layout of the image that tools/mkprog.sh writes. The test builds
    # tiny objects with the compiler of the host and needs no ESP-IDF; a
    # machine without the binutils skips itself and still passes.
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(
            NAME mkprog
            COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/tools/test_mkprog.py"
        )
        set_tests_properties(mkprog PROPERTIES TIMEOUT 60)
    endif()
endif()
