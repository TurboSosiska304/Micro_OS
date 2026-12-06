/*
 * Micro OS — x86-64 Intel 8265 discovery, firmware and health reporting.
 *
 * Facts from drivers/net/wireless/intel/iwlwifi/iwl-csr.h, fw/file.h and
 * pcie/trans.c (GPL-2.0, Linux v6.12); code written here (MIT).
 *
 * Discovery is read-only apart from the PCI/CSR power steps in wifi_8265.c.
 * Loading firmware and waiting for ALIVE are separate, explicit operations:
 * the boot and the default `wifi start` only report a dry run. No scan,
 * association or frame transmission is implemented in this slice.
 */
#include "port_x86_64_wifi.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "kernel/errno.h"
#include "kernel/kmm.h"
#include "kernel/kmod.h"
#include "kernel/log.h"
#include "kernel/version.h"
#include "kshell/kshell.h"
#include "libc/stdlib.h"
#include "wifi/iwl8265_fw.h"
#include "wifi/iwl8265_fw_file.h"
#include "wifi/iwl8265_loader.h"

static kmod_state_t g_wifi_status = KMOD_SKIP;
static char g_wifi_info[KMOD_INFO_MAX] = "no Intel 8265 found";
static bool g_wifi_registered;
static struct wifi_iwl8265_fw_file g_firmware_file;
static struct wifi_iwl8265_fw g_firmware;
static bool g_firmware_parsed;
static k_u32_t g_firmware_crc;
static struct wifi_iwl8265_alive g_alive;
static const char *g_firmware_error = "firmware file cannot be read";
static char g_wifi_last_result[512];
static k_size_t g_wifi_last_len;

static void wifi_note_reset(void)
{
    g_wifi_last_result[0] = '\0';
    g_wifi_last_len = 0u;
}

static void wifi_note(const char *fmt, ...)
{
    char msg[256];
    va_list args;
    int n;
    k_size_t add;
    k_size_t space;

    va_start(args, fmt);
    n = vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);
    if (n < 0) {
        return;
    }
    kshell_printf("%s", msg);

    add = (k_size_t)n;
    if (add >= sizeof(msg)) {
        add = sizeof(msg) - 1u;
    }
    space = (g_wifi_last_len < sizeof(g_wifi_last_result) - 1u)
                ? (sizeof(g_wifi_last_result) - 1u - g_wifi_last_len)
                : 0u;
    if (add > space) {
        add = space;
    }
    if (add > 0u) {
        memcpy(g_wifi_last_result + g_wifi_last_len, msg, add);
        g_wifi_last_len += add;
        g_wifi_last_result[g_wifi_last_len] = '\0';
    }
}

static void wifi_set_kmod(kmod_state_t state, const char *info)
{
    k_size_t i;

    g_wifi_status = state;
    if (info == NULL) {
        g_wifi_info[0] = '\0';
    } else {
        snprintf(g_wifi_info, sizeof(g_wifi_info), "%s", info);
    }

    for (i = 0u; i < kmod_count(); i++) {
        const struct kmod *mod = kmod_get(i);
        if (mod != NULL && mod->name != NULL && strcmp(mod->name, "wifi") == 0) {
            struct kmod *writable = (struct kmod *)mod;
            writable->state = state;
            snprintf(writable->info, sizeof(writable->info), "%s", g_wifi_info);
            break;
        }
    }
}

static int wifi_check(void)
{
    if (g_wifi_status == KMOD_OK) {
        return 0;
    }
    if (g_wifi_status == KMOD_DEGRADED) {
        return 1;
    }
    if (g_wifi_status == KMOD_SKIP) {
        return 2;
    }
    return -1;
}

static const char *wifi_detail(void)
{
    return g_wifi_info;
}

static void wifi_state_set(enum wifi_8265_phase phase, const char *reason)
{
    struct wifi_8265_state *live = (struct wifi_8265_state *)wifi_8265_state();
    k_size_t i;

    live->phase = phase;
    live->reason[0] = '\0';
    if (reason != NULL) {
        for (i = 0u; i + 1u < sizeof(live->reason) && reason[i] != '\0'; i++) {
            live->reason[i] = reason[i];
        }
        live->reason[i] = '\0';
        klog(K_LOG_LEVEL_INFO, "wifi: state %s: %s", wifi_8265_phase_name(phase), reason);
    } else {
        klog(K_LOG_LEVEL_INFO, "wifi: state %s", wifi_8265_phase_name(phase));
    }
}

static int wifi_mod_init(void)
{
    const struct wifi_8265_state *state;
    int rc = wifi_8265_attach();

    if (rc != 0) {
        const struct wifi_8265_state *live = wifi_8265_state();

        /* The bring-up reason names the step that stopped the card; "PCI
         * attach failed" would hide a dead MAC behind a bus error. */
        wifi_set_kmod(KMOD_FAIL, live->reason[0] != '\0' ? live->reason : "PCI attach failed");
        return rc;
    }

    state = wifi_8265_state();
    if (!state->present) {
        wifi_state_set(WIFI_8265_PHASE_SKIP, "no Intel 8265 found");
        wifi_set_kmod(KMOD_SKIP, "no Intel 8265 found");
        return 0;
    }

    /* attach() already did the bring-up and left the card in POWER_UP.
     * Do not run the legacy power_sequence() again. */
    wifi_set_kmod(KMOD_SKIP, "card powered; firmware not loaded");
    return 0;
}

static const struct kmod g_wifi_mod = {
    .name = "wifi",
    .desc = "Intel 8265 PCIe radio",
    .init = wifi_mod_init,
    .check = wifi_check,
    .detail = wifi_detail,
};

/* --- firmware file and parser ------------------------------------------------ */

static const char *wifi_fw_error(enum wifi_iwl8265_fw_result result)
{
    switch (result) {
    case WIFI_IWL8265_FW_UNSUPPORTED:
        return "unsupported firmware API";
    case WIFI_IWL8265_FW_NOSPACE:
        return "too many firmware sections";
    default:
        return "invalid firmware container";
    }
}

static int wifi_read_firmware(void)
{
    enum wifi_iwl8265_fw_file_result file_result;
    enum wifi_iwl8265_fw_result parse_result;

    if (g_firmware_file.data != NULL) {
        kmm_free(g_firmware_file.data);
        memset(&g_firmware_file, 0, sizeof(g_firmware_file));
    }
    g_firmware_parsed = false;
    g_firmware_crc = 0u;
    g_firmware_error = "firmware file cannot be read";

    file_result = wifi_iwl8265_fw_file_load(&g_firmware_file);
    if (file_result == WIFI_IWL8265_FW_FILE_NONE) {
        wifi_set_kmod(KMOD_SKIP, "no iwlwifi-8265-22..36.ucode file");
        klog(K_LOG_LEVEL_INFO, "wifi: no iwlwifi-8265-22..36.ucode file, firmware load skipped");
        return 2;
    }
    if (file_result != WIFI_IWL8265_FW_FILE_OK) {
        const char *reason = "firmware file cannot be read";

        if (file_result == WIFI_IWL8265_FW_FILE_NOMEM) {
            reason = "no memory for firmware file";
        } else if (file_result == WIFI_IWL8265_FW_FILE_TOO_BIG) {
            reason = "firmware file is too large";
        }
        g_firmware_error = reason;
        wifi_set_kmod(KMOD_FAIL, reason);
        return -1;
    }

    parse_result = wifi_iwl8265_fw_parse(g_firmware_file.data, g_firmware_file.size, &g_firmware);
    if (parse_result == WIFI_IWL8265_FW_UNSUPPORTED) {
        wifi_set_kmod(KMOD_SKIP, "firmware API is outside 22..36");
        return 2;
    }
    if (parse_result != WIFI_IWL8265_FW_OK) {
        g_firmware_error = wifi_fw_error(parse_result);
        wifi_set_kmod(KMOD_FAIL, g_firmware_error);
        return -1;
    }
    g_firmware_parsed = true;
    g_firmware_crc = wifi_iwl8265_crc32(g_firmware_file.data, g_firmware_file.size);

    /* The path, the size and the checksum are the proof that the right file
     * arrived on the metal; the API says which card generation it is for. */
    klog(K_LOG_LEVEL_INFO, "wifi: firmware: %s api %u, %u bytes ok (crc32 0x%08x)",
         g_firmware_file.path, (unsigned)g_firmware.api, (unsigned)g_firmware_file.size,
         (unsigned)g_firmware_crc);
    wifi_note("wifi: firmware: %s api %u, %u bytes\n", g_firmware_file.path,
              (unsigned)g_firmware.api, (unsigned)g_firmware_file.size);
    return 0;
}

/* --- x86-64 operations for the portable loader ------------------------------- */

static k_u32_t wifi_loader_read_prph(void *context, k_u32_t offset)
{
    (void)context;
    return iwl8265_prph_read(offset);
}

static void wifi_loader_write_prph(void *context, k_u32_t offset, k_u32_t value)
{
    (void)context;
    iwl8265_prph_write(offset, value);
}

static k_u64_t wifi_loader_phys(void *context, const void *buffer)
{
    (void)context;
    return port_x86_64_dma_phys(buffer);
}

static k_u64_t wifi_loader_now(void *context)
{
    (void)context;
    return port_x86_64_ticks();
}

/* The wrappers have the callback shape; keeping them separate makes it clear
 * that the portable loader never includes an x86 header. */
static k_u32_t wifi_loader_read(void *context, k_u32_t offset)
{
    (void)context;
    return iwl8265_csr_read(offset);
}

static void wifi_loader_write(void *context, k_u32_t offset, k_u32_t value)
{
    (void)context;
    iwl8265_csr_write(offset, value);
}

static void wifi_loader_write64(void *context, k_u32_t offset, k_u64_t value)
{
    (void)context;
    iwl8265_csr_write(offset, (k_u32_t)value);
    iwl8265_csr_write(offset + 4u, (k_u32_t)(value >> 32));
}

static const struct wifi_iwl8265_load_ops g_load_ops = {
    NULL,
    wifi_loader_read,
    wifi_loader_write,
    wifi_loader_write64,
    wifi_loader_read_prph,
    wifi_loader_write_prph,
    wifi_loader_phys,
    wifi_loader_now,
};

static int wifi_append(char *buf, k_size_t size, int n, const char *fmt, ...)
{
    va_list args;
    int written;

    if (n < 0) {
        return n;
    }
    if ((k_size_t)n >= size) {
        return (int)size - 1;
    }

    va_start(args, fmt);
    written = vsnprintf(buf + n, size - (k_size_t)n, fmt, args);
    va_end(args);

    if (written < 0) {
        return n;
    }
    if ((k_size_t)written >= size - (k_size_t)n) {
        return (int)size - 1;
    }
    return n + written;
}

const char *port_x86_64_wifi_format(char *buf, k_size_t size)
{
    static const k_u32_t steps[] = {WIFI_8265_STEP_PCI, WIFI_8265_STEP_APM, WIFI_8265_STEP_RESET,
                                    WIFI_8265_STEP_READY, WIFI_8265_STEP_EEPROM};
    const struct wifi_8265_state *state = wifi_8265_state();
    k_size_t i;
    int n = 0;

    if (buf == NULL || size == 0u) {
        return "";
    }

    buf[0] = '\0';
    n = wifi_append(buf, size, n, "wifi: build %s (phase %s)\n", kernel_version(),
                    wifi_8265_phase_name(state->phase));
    n = wifi_append(buf, size, n, "wifi: ID 8086:24fd rev %02x at %02x:%02x.%x\n",
                    (unsigned)state->revision, (unsigned)state->bus, (unsigned)state->slot,
                    (unsigned)state->function);

    for (i = 0u; i < sizeof(steps) / sizeof(steps[0]); i++) {
        n = wifi_append(buf, size, n, "wifi: bring-up %s: %s\n", wifi_8265_step_name(steps[i]),
                        (state->bringup & steps[i]) != 0u ? "ok" : "--");
    }

    if ((state->bringup & WIFI_8265_STEP_EEPROM) != 0u) {
        n = wifi_append(buf, size, n, "wifi: CSR_HW_REV 0x%08x, HW_IF_CONFIG 0x%08x\n",
                        (unsigned)state->hw_rev, (unsigned)state->hw_if_config);
        n = wifi_append(buf, size, n, "wifi: EEPROM 0x%08x, EEPROM_GP 0x%08x, OTP_GP 0x%08x\n",
                        (unsigned)state->eeprom, (unsigned)state->eeprom_gp,
                        (unsigned)state->otp_gp);
    } else {
        n = wifi_append(buf, size, n,
                        "wifi: identity and EEPROM not read; the card did not answer bring-up\n");
    }

    n = wifi_append(buf, size, n, "wifi: BAR0 0x%x%08x+0x%x\n", (unsigned)(state->bar0 >> 32),
                    (unsigned)state->bar0, (unsigned)state->bar0_size);

    if (g_firmware_parsed) {
        n = wifi_append(buf, size, n,
                        "wifi: firmware API %u build %u, %s, %u bytes, "
                        "crc32 0x%08x\n",
                        (unsigned)g_firmware.api, (unsigned)g_firmware.build, g_firmware.version,
                        (unsigned)g_firmware_file.size, (unsigned)g_firmware_crc);
    } else {
        n = wifi_append(buf, size, n, "wifi: firmware not loaded\n");
    }

    wifi_append(buf, size, n, "wifi: state %s, module %s, %s\n", wifi_8265_phase_name(state->phase),
                kmod_state_name(g_wifi_status),
                state->reason[0] != '\0' ? state->reason : g_wifi_info);
    return buf;
}

static void wifi_print_info(void)
{
    char buf[2048];

    port_x86_64_wifi_format(buf, sizeof(buf));
    kshell_write(buf, strlen(buf));
}

/* The last N records of the ring, oldest first within the requested window.
 * The default is everything the ring still holds; the port and /proc expose
 * the same formatter, so the shell and the file never disagree. */
static int wifi_print_trace(int argc, char **argv)
{
    k_u32_t count = wifi_8265_trace_count();
    k_u32_t want = count;
    char line[128];
    k_u32_t i;

    if (argc == 3) {
        char *end = NULL;
        unsigned long value = microos_strtoul(argv[2], &end, 10);

        if (end == argv[2] || *end != '\0' || value == 0ul) {
            wifi_note("usage: wifi trace [count]\n");
            return KSHELL_ERROR;
        }
        want = value > count ? count : (k_u32_t)value;
    } else if (argc != 2) {
        wifi_note("usage: wifi trace [count]\n");
        return KSHELL_ERROR;
    }

    kshell_printf("wifi trace: %u kept of %u since reset\n", count, wifi_8265_trace_total());
    for (i = count - want; i < count; i++) {
        kshell_printf("%s\n", wifi_8265_trace_line(i, line, sizeof(line)));
    }
    return KSHELL_OK;
}

static int wifi_start(bool confirmed)
{
    const struct wifi_8265_state *state = wifi_8265_state();
    int rc;

    wifi_note_reset();
    wifi_note("wifi: start%s: phase %s\n", confirmed ? " --yes" : "",
              wifi_8265_phase_name(state->phase));

    if (!state->present) {
        wifi_note("wifi: no Intel 8265, nothing to start\n");
        return KSHELL_OK;
    }
    if (!confirmed) {
        wifi_note("wifi: dry run: would power the card and load iwlwifi-8265 firmware; "
                  "use wifi start --yes\n");
        return KSHELL_OK;
    }
    if (state->phase == WIFI_8265_PHASE_ALIVE || state->phase == WIFI_8265_PHASE_READY) {
        wifi_note("wifi: firmware is already alive\n");
        return KSHELL_OK;
    }
    if (state->phase == WIFI_8265_PHASE_FAILED) {
        wifi_note("wifi: the card is in a failed state: %s\n", state->reason);
        return KSHELL_ERROR;
    }

    /* Validate the card before touching the file: a card that did not answer
     * bring-up must not be fed a firmware, even when the file is present. */
    if (state->phase != WIFI_8265_PHASE_POWER_UP) {
        wifi_note("wifi: card phase is %s, cannot load firmware\n",
                  wifi_8265_phase_name(state->phase));
        return KSHELL_ERROR;
    }

    rc = wifi_read_firmware();
    if (rc == 2) {
        wifi_state_set(WIFI_8265_PHASE_SKIP, "firmware missing or unsupported");
        wifi_set_kmod(KMOD_SKIP, "no iwlwifi-8265-22..36.ucode file");
        wifi_note("wifi: skipped: install iwlwifi-8265-36.ucode (API 22..36) in "
                  "/etc/firmware\n");
        return KSHELL_OK;
    }
    if (rc != 0) {
        wifi_state_set(WIFI_8265_PHASE_FAILED, g_firmware_error);
        wifi_note("wifi: %s\n", g_firmware_error);
        return KSHELL_ERROR;
    }

    wifi_state_set(WIFI_8265_PHASE_FW_LOADING, "loading ucode");
    rc = wifi_iwl8265_load(&g_firmware, &g_load_ops, &g_alive);
    if (rc != 0) {
        const char *lerr = wifi_iwl8265_loader_last_error();
        wifi_state_set(WIFI_8265_PHASE_FAILED, "firmware load or ALIVE failed");
        wifi_set_kmod(KMOD_FAIL, "firmware load or ALIVE failed");
        if (lerr != NULL && lerr[0] != '\0') {
            wifi_note("wifi: firmware load failed: %s\n", lerr);
        } else {
            wifi_note("wifi: firmware load failed; see the timeout/error line above\n");
        }
        return KSHELL_ERROR;
    }

    wifi_state_set(WIFI_8265_PHASE_ALIVE, "alive notification received");
    /* The line the metal gate asks for: the card answered with ALIVE. */
    wifi_note("wifi: ALIVE status 0x%04x, LMAC %u.%u, UMAC %u.%u\n", (unsigned)g_alive.status,
              (unsigned)g_alive.lmac_major, (unsigned)g_alive.lmac_minor,
              (unsigned)g_alive.umac_major, (unsigned)g_alive.umac_minor);
    /* MAC comes from NVM; reading it needs CSR_EEPROM_REG CMD (a write we do
     * not issue). Report the NVM/OTP status words we already read safely. */
    wifi_note("wifi: NVM EEPROM 0x%08x EEPROM_GP 0x%08x OTP_GP 0x%08x (no NVM read cmd)\n",
              (unsigned)state->eeprom, (unsigned)state->eeprom_gp, (unsigned)state->otp_gp);

    /*
     * Linux sequence after ALIVE (dmesg-watch.txt 1759.472294..1759.516766):
     * apm_stop ("Stop card, put in low power state", "stop master") then
     * apm_init + apm_config restart before the next firmware stage. We follow
     * the same stop->init->config order so the log matches Linux line by line.
     * The single-stage runtime load is already done, so after restart the card
     * is back in a powered, no-firmware state (the honest state).
     */
    wifi_8265_apm_stop();
    rc = wifi_8265_apm_restart();
    if (rc != 0) {
        wifi_state_set(WIFI_8265_PHASE_FAILED, "apm_restart after ALIVE failed");
        wifi_set_kmod(KMOD_FAIL, "apm restart after ALIVE failed");
        wifi_note("wifi: apm_stop/apm_init restart after ALIVE failed\n");
        return KSHELL_ERROR;
    }
    wifi_state_set(WIFI_8265_PHASE_POWER_UP, "apm restart after ALIVE (stop->init->config)");
    wifi_set_kmod(KMOD_DEGRADED, "alive seen; restarted after ALIVE (no 2nd-stage load)");
    wifi_note("wifi: apm_stop -> apm_init/apm_config after ALIVE (restart), SCD 0x%08x\n",
              (unsigned)g_alive.scd_base);
    return KSHELL_OK;
}

static int wifi_scan_cmd(int argc, char **argv)
{
    const struct wifi_8265_state *state = wifi_8265_state();

    if (argc == 3 && strcmp(argv[2], "--virtual") != 0) {
        wifi_note("usage: wifi scan [--virtual]\n");
        return KSHELL_ERROR;
    }
    if (argc != 2 && argc != 3) {
        wifi_note("usage: wifi scan [--virtual]\n");
        return KSHELL_ERROR;
    }

    (void)state;
    /*
     * W5a: transport and parser are proven on the host virtual device.
     * On metal there is still no associated radio/scan backend, so report the
     * honest state instead of pretending to have found networks.
     */
    wifi_note("wifi: scan: SKIP (not associated)\n");
    return KSHELL_OK;
}

static int cmd_wifi(int argc, char **argv)
{
    if (argc == 1 || (argc == 2 && strcmp(argv[1], "info") == 0)) {
        wifi_print_info();
        return g_wifi_status == KMOD_FAIL ? KSHELL_ERROR : KSHELL_OK;
    }
    if (argc >= 2 && strcmp(argv[1], "start") == 0) {
        bool yes = false;
        int i;

        for (i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--yes") == 0) {
                yes = true;
            }
        }
        return wifi_start(yes);
    }
    if (argc >= 2 && strcmp(argv[1], "trace") == 0) {
        return wifi_print_trace(argc, argv);
    }
    if (argc >= 2 && strcmp(argv[1], "scan") == 0) {
        return wifi_scan_cmd(argc, argv);
    }
    wifi_note("usage: wifi [info|start [--yes]|trace [count]|scan [--virtual]]\n");
    return KSHELL_ERROR;
}

static bool g_command_registered;

void port_x86_64_wifi_init(void)
{
    if (!g_wifi_registered && kmod_register(&g_wifi_mod) == 0) {
        g_wifi_registered = true;
    }
    if (!g_command_registered &&
        kshell_register("wifi", "Intel 8265 radio status", cmd_wifi) == 0) {
        g_command_registered = true;
    }
}

static int wifi_split(char *line, char *argv[], int max)
{
    int argc = 0;
    char *p = line;

    while (*p != '\0' && argc < max) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        argv[argc++] = p;
        while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        *p++ = '\0';
    }
    return argc;
}

const char *port_x86_64_wifi_ctl(const char *cmd, char *buf, k_size_t size)
{
    char line[128];
    char *argv[8];
    int argc;
    k_size_t i = 0u;

    if (buf == NULL || size == 0u) {
        return "";
    }
    buf[0] = '\0';
    wifi_note_reset();

    if (cmd == NULL) {
        cmd = "info";
    }
    while (cmd[i] != '\0' && i + 1u < sizeof(line)) {
        line[i] = cmd[i];
        i++;
    }
    line[i] = '\0';

    argc = wifi_split(line, argv, 8);
    if (argc == 0 || strcmp(argv[0], "info") == 0) {
        port_x86_64_wifi_format(buf, size);
        return buf;
    }
    if (strcmp(argv[0], "start") == 0) {
        bool yes = false;
        int j;

        for (j = 1; j < argc; j++) {
            if (strcmp(argv[j], "--yes") == 0) {
                yes = true;
            }
        }
        (void)wifi_start(yes);
        /* Return the action result; if it was empty, return status. */
        if (g_wifi_last_result[0] != '\0') {
            snprintf(buf, size, "%s", g_wifi_last_result);
        } else {
            port_x86_64_wifi_format(buf, size);
        }
        return buf;
    }
    if (strcmp(argv[0], "scan") == 0) {
        (void)wifi_scan_cmd(argc, argv);
        if (g_wifi_last_result[0] != '\0') {
            snprintf(buf, size, "%s", g_wifi_last_result);
        } else {
            snprintf(buf, size, "wifi: scan: no result\n");
        }
        return buf;
    }
    if (strcmp(argv[0], "trace") == 0) {
        /* Return the trace text. */
        port_x86_64_wifi_trace_format(buf, size);
        return buf;
    }

    snprintf(buf, size, "wifi: unknown command: %s\n", argv[0]);
    return buf;
}

const char *port_x86_64_wifi_kmod_state_name(void)
{
    return kmod_state_name(g_wifi_status);
}
