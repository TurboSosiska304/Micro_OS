/*
 * Micro OS — unit test runner.
 *
 * The tests run inside a kernel task: this way they exercise the very same
 * task API that the applications on the device will use.
 */
#include <stdatomic.h>

#include "ktest.h"
#include "tests/tests.h"

#include <stdio.h>
#include <unistd.h>

#include "kernel/sched.h"
#include "kernel/task.h"
#include "port_host.h"

/*
 * A run that never ends is a failed run, but the race detector instruments
 * every access of a two-core kernel and needs roughly four times the plain
 * suite on a loaded host. The guard stays; only its budget grows for the
 * instrumented build (the same number is the TIMEOUT of the test in
 * tests/CMakeLists.txt).
 */
#ifdef MICROOS_TSAN
#define TEST_LIMIT_S 300u
#else
#define TEST_LIMIT_S 120u
#endif

static atomic_bool g_done;
static int g_result;

static void run_tests(void *arg)
{
    K_UNUSED(arg);

    test_version();
    /*
     * The cases of the Intel 8265 probe are the build of the WiFi feature:
     * the subset with MICRO_OS_WIFI=OFF is the kernel without it, and the
     * header and the probe are not there to run them.
     */
#if MICRO_OS_WIFI
    test_wifi_8265_fw();
    test_wifi_8265_fw_file();
    test_wifi_8265_regs();
    test_wifi_8265_power();
    test_wifi_8265_attach();
    test_wifi_8265_virtual();
    test_wifi_8265_trace();
#endif
    test_board();
    test_log();
    test_logfile();
    test_ansi();
    test_port();
    test_port_dma();
    test_blockdev();
    test_blockdev_cache();
    test_blockdev_sync_lock();
    test_blockdev_fault();
    test_blockdev_view();
    test_partition();
    test_root();
    test_volume();
    test_install();
    test_install_fs();
    test_power();
    test_render();
    test_task();
    /* test_guard(); */ /* temp */
    test_mm();
    test_sched();
    test_sched_queue();
    test_smp();
    test_wait();
    test_idle();
    test_kmod();
    test_kmm();
    test_exec();
    test_fuzz();
    test_mfs();
    test_mfs_format();
    test_mfs_journal();
    test_mfs_fault();
    test_mfs_persistence();
    test_persist_live();
    test_mfs_repair();
    test_mfs_many();
    test_mfs_chain();
    test_mfs_big();
    test_mkfs_image();
    test_vfs();
    test_ramfs();
    test_fs_fat();
    test_fs_ext2();
    test_sysfs();
    test_ui();
    test_ui_windows();
    test_ui_palette();
    test_ui_term();
    test_ui_wm();
    test_wm_coalesce();
    test_fb_ops();
    test_fb_parity();
    test_input_debounce();
    test_input_hid();
    test_ps2();
    test_ps2_mouse();
    test_acpi_fadt();
    test_xhci_portsc();
    test_bt_hci();
    test_gpu_amd();
    test_battery_soc();
    test_fb_draw();
    test_rtc();
    test_ir_nec();
    test_sound_detect();
    test_console_sinks();
    test_telnet();
    test_text_wrap();
    test_tty();
    test_ksys();
    test_ksys_process();
    test_users();
    test_session();
    test_libc();
    test_kshell();
    test_kshell_pipe();
    test_kshell_jobs();
    test_initd();
    test_config();
    test_settings();
    test_timezone();
    test_gpu_intel();
    test_gpu_intel_ggtt();
    test_gpu_intel_soft();
    test_gpu_intel_fb();
    test_gpu_intel_dpll_ddi();
    test_gpu_intel_power();
    test_gpu_intel_vbt();
    test_gpu_ring();
#if MICRO_OS_NET
    test_dhcp();
#endif
#if MICRO_OS_NET && MICRO_OS_NET_HTTP && MICRO_OS_NET_HTTP_SERVER && MICRO_OS_NET_NTP &&           \
    MICRO_OS_NET_MQTT
    test_net();
    test_httpd();
    test_http_keepalive();
    test_ota();
    test_pkg();
#if MICRO_OS_TLS && MICRO_OS_NET
    test_tls();
#endif
#endif
    test_boot();
#if MICRO_OS_WIFI
    test_wifi();
#endif
    test_sign();
    test_progs();
    test_zlib();
    test_pcre2();
    test_lua();
    test_zstd();
    test_awk();
    test_userland_float();
    test_bc();
    test_file();
    test_sqlite();
    test_gfx3d();
    test_gfx3d_raster();
    test_gfx3d_texture();
    test_gfx3d_bench();

    g_result = ktest_summary();
    atomic_store_explicit(&g_done, true, memory_order_release);
}

int main(void)
{
    struct task *runner;

    printf("Micro OS unit tests\n\n");

    k_sched_init();
    port_host_start_tick(1);

    runner = task_create("test-runner", run_tests, NULL, TASK_PRIO_DEFAULT);
    if (runner == NULL) {
        printf("cannot create the test runner task\n");
        return 1;
    }

    /*
     * A run that does not end is a failed run: the runner stops itself
     * instead of leaving the CI to wait forever.
     */
    {
        const useconds_t limit = (useconds_t)TEST_LIMIT_S * 1000u * 1000u;
        useconds_t waited = 0;

        while (!atomic_load_explicit(&g_done, memory_order_acquire) && waited < limit) {
            usleep(1000);
            waited += 1000;
        }

        if (!g_done) {
            printf("\nthe tests did not end in %u second(s), stopping\n", (unsigned)TEST_LIMIT_S);
            g_result = 2;
        }
    }

    port_host_stop_tick();

    return g_result;
}
