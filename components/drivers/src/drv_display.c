/*
 * Micro OS — display driver (ST7789v2, 135x240) on the StickC Plus2.
 *
 * The framebuffer lives in PSRAM and is flushed to the panel over SPI.
 * The driver draws a test pattern during the initialisation, so that a
 * broken panel or a wrong orientation is visible at once.
 */
#include "drivers/board_pins.h"
#include "drivers/drivers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "kernel/types.h"

/*
 * The GRAM of the ST7789V2 is 240x320, the glass of the 1.14" panel shows
 * only a part of it. Without the offset the image is shifted and the rest
 * of the screen is garbage.
 *
 * The offsets can be changed at runtime with the "display" command of the
 * shell, so that the right values can be found without reflashing.
 */
#define LCD_X_OFFSET 52
#define LCD_Y_OFFSET 40

static int s_offset_x = LCD_X_OFFSET;
static int s_offset_y = LCD_Y_OFFSET;

/*
 * The turn of the picture for its viewer, in quarter turns clockwise.
 * The controller keeps its portrait MADCTL for ever: turning the
 * controller would move the visible area of the glass (its offset is a
 * property of the panel, not of the picture), and every quarter turn
 * would need its own pair of magic numbers. The drawing turns instead —
 * see drivers/fb_draw.h, the arithmetic of it is tested on the host.
 */
static int s_rotation;

/* The scale of the 5x7 font: a system of /etc asks for 1 or 2 (ADR 0021). */
static int s_font_scale = 1;

/*
 * The mode the panel drives its colors in. Without a command at boot
 * this glass shows a negative: the background painted black comes out
 * white and the text comes out dark. INVON is sent in the init, and
 * `display invert` in the shell flips it live — the right mode for a
 * panel of another model is found with the eyes, without reflashing.
 */
static bool s_inverted;

/*
 * The test picture of `display draw` owns the glass while it is up: a
 * command that tests the panel with it must see the picture and not a
 * dialogue drawn over it. The renderer of the console is dropped while
 * this is set (the framebuffer keeps the test picture), and the dialogue
 * comes back with the next output of the shell - the prompt that follows
 * the command is the first line of it. The flag is read by the task that
 * draws the console, hence volatile.
 */
static volatile bool s_demo;

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "drivers/display.h"
#include "drivers/fb_draw.h"
#include "drivers/internal.h"
#include "graphics/font.h"
#include "graphics/tft_console.h"
#include "kernel/kmod.h"
#include "settings/settings.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "kernel/log.h"
#include "kernel/render.h"
#include "kernel/sched.h"
#include "kshell/kshell.h"

#define LCD_SPI_HOST SPI2_HOST
/*
 * Through the GPIO matrix the SPI master works up to 26.7 MHz, so the
 * clock is set to 20 MHz (80 MHz / 4).
 */
#define LCD_HZ (20 * 1000 * 1000)

static uint16_t *s_fb;
static spi_device_handle_t s_dev;
static bool s_initialised;

/*
 * The panel is one piece of hardware: the command, the data, the window
 * and the pixels are a sequence that no other task may step into the
 * middle of. A second task that writes its own pixels in the middle of a
 * flush changes the meaning of the commands on the wire and the panel
 * shows a picture that was never drawn. The lock is recursive because the
 * functions of the panel call each other.
 */
static SemaphoreHandle_t s_lock;

static void display_lock(void)
{
    if (s_lock != NULL) {
        (void)xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    }
}

static void display_unlock(void)
{
    if (s_lock != NULL) {
        (void)xSemaphoreGiveRecursive(s_lock);
    }
}

/* The framebuffer seen the way its viewer sees it (the caller holds the
 * lock; the size of the picture needs no pixels, the view may have none). */
static void display_view(struct fb_view *view)
{
    fb_view_init(view, s_fb, LCD_WIDTH, LCD_HEIGHT, s_rotation);
}

/*
 * The SPI DMA of the ESP32 cannot read from the PSRAM, so the framebuffer is
 * copied into this internal DMA-capable buffer in pieces. The buffer is
 * allocated from the heap (not static DRAM) so it does not consume the fixed
 * window of a program (ADR 0018).
 */
#define LCD_CHUNK_SIZE 4092
static uint8_t *s_chunk;

static void lcd_write_command(uint8_t cmd)
{
    gpio_set_level(PIN_LCD_DC, 0);
    gpio_set_level(PIN_LCD_CS, 0);
    spi_transaction_t trans = {
        .length = 8,
        .tx_buffer = &cmd,
    };
    spi_device_polling_transmit(s_dev, &trans);
    gpio_set_level(PIN_LCD_CS, 1);
}

static void lcd_write_data(const uint8_t *data, size_t len)
{
    if (len == 0) {
        return;
    }

    gpio_set_level(PIN_LCD_DC, 1);
    gpio_set_level(PIN_LCD_CS, 0);
    spi_transaction_t trans = {
        .length = len * 8,
        .tx_buffer = data,
    };
    spi_device_polling_transmit(s_dev, &trans);
    gpio_set_level(PIN_LCD_CS, 1);
}

static void lcd_write_data8(uint8_t value)
{
    lcd_write_data(&value, 1);
}

static void lcd_init_panel(void)
{
    gpio_set_level(PIN_LCD_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_LCD_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_LCD_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(120));

    lcd_write_command(0x36); /* MADCTL: portrait, BGR */
    lcd_write_data8(0x08);
    lcd_write_command(0x21); /* INVON: the colors as they are painted */
    s_inverted = true;
    lcd_write_command(0x3A); /* 16 bits per pixel */
    lcd_write_data8(0x05);
    lcd_write_command(0xB2); /* display control */
    lcd_write_data8(0x0C);
    lcd_write_data8(0x0C);
    lcd_write_data8(0x00);
    lcd_write_data8(0x33);
    lcd_write_data8(0x33);
    lcd_write_command(0xB7); /* gate control */
    lcd_write_data8(0x35);
    lcd_write_command(0xBB); /* VCOMS */
    lcd_write_data8(0x28);
    lcd_write_command(0xC0); /* power control 1 */
    lcd_write_data8(0x2C);
    lcd_write_command(0xC2); /* power control 2 */
    lcd_write_data8(0x01);
    lcd_write_data8(0xFF);
    lcd_write_command(0xC3); /* power control 3 */
    lcd_write_data8(0x10);
    lcd_write_command(0xC4); /* power control 4 */
    lcd_write_data8(0x20);
    lcd_write_command(0xC6); /* VCOM control */
    lcd_write_data8(0x0F);
    lcd_write_command(0xD0); /* gamma */
    lcd_write_data8(0xA4);
    lcd_write_data8(0xA1);
    lcd_write_command(0xE0);
    {
        static const uint8_t gamma_pos[] = {0xD0, 0x00, 0x02, 0x07, 0x0A, 0x28, 0x32,
                                            0x44, 0x42, 0x06, 0x0E, 0x12, 0x14, 0x17};
        lcd_write_data(gamma_pos, sizeof(gamma_pos));
    }
    lcd_write_command(0xE1);
    {
        static const uint8_t gamma_neg[] = {0xD0, 0x00, 0x02, 0x07, 0x0A, 0x28, 0x31,
                                            0x54, 0x47, 0x0E, 0x1C, 0x17, 0x1B, 0x1E};
        lcd_write_data(gamma_neg, sizeof(gamma_neg));
    }

    lcd_write_command(0x11); /* sleep out */
    vTaskDelay(pdMS_TO_TICKS(120));
    lcd_write_command(0x29); /* display on */
}

static void lcd_set_window(int x, int y, int w, int h)
{
    uint8_t data[4];
    int first_row = y + s_offset_y;
    int last_row = first_row + h - 1;
    int first_col = x + s_offset_x;
    int last_col = first_col + w - 1;

    lcd_write_command(0x2A); /* column address */
    data[0] = (uint8_t)(first_col >> 8);
    data[1] = (uint8_t)(first_col & 0xFF);
    data[2] = (uint8_t)(last_col >> 8);
    data[3] = (uint8_t)(last_col & 0xFF);
    lcd_write_data(data, 4);

    lcd_write_command(0x2B); /* row address */
    data[0] = (uint8_t)(first_row >> 8);
    data[1] = (uint8_t)(first_row & 0xFF);
    data[2] = (uint8_t)(last_row >> 8);
    data[3] = (uint8_t)(last_row & 0xFF);
    lcd_write_data(data, 4);

    lcd_write_command(0x2C); /* memory write */
}

static void lcd_flush(void)
{
    const k_size_t total = (k_size_t)LCD_WIDTH * LCD_HEIGHT * 2;
    k_size_t offset = 0;

    if (s_fb == NULL || s_chunk == NULL) {
        return;
    }

    lcd_set_window(0, 0, LCD_WIDTH, LCD_HEIGHT);

    gpio_set_level(PIN_LCD_DC, 1);
    gpio_set_level(PIN_LCD_CS, 0);

    while (offset < total) {
        k_size_t chunk = LCD_CHUNK_SIZE;

        if (chunk > total - offset) {
            chunk = total - offset;
        }

        memcpy(s_chunk, ((const uint8_t *)s_fb) + offset, chunk);

        spi_transaction_t trans = {
            .length = chunk * 8,
            .tx_buffer = s_chunk,
        };

        spi_device_polling_transmit(s_dev, &trans);
        offset += chunk;
    }

    gpio_set_level(PIN_LCD_CS, 1);
}

static void lcd_draw_test_pattern(void)
{
    static const uint16_t bars[] = {
        0xF800, 0x07E0, 0x001F, 0xFFE0, 0xF81F, 0x07FF, 0xFFFF, 0x0000,
    };
    int x;
    int y;

    if (s_fb == NULL) {
        return;
    }

    for (y = 0; y < LCD_HEIGHT; y++) {
        for (x = 0; x < LCD_WIDTH; x++) {
            uint16_t color;

            if (y < 4 || y >= LCD_HEIGHT - 4 || x < 4 || x >= LCD_WIDTH - 4) {
                color = 0xFFFF; /* white border */
            } else {
                int band = (x * (int)(sizeof(bars) / sizeof(bars[0]))) / LCD_WIDTH;
                color = bars[band];
            }

            s_fb[y * LCD_WIDTH + x] = color;
        }
    }

    lcd_flush();
}

/* --- the picture the console of the shell draws on --- */

/*
 * The console of the shell draws through the renderer of the kernel and
 * never through the panel: this block is the panel saying that it is a
 * picture. The turn, the inversion and the clipping stay where they are,
 * and the console asks for the size every time it draws - a turned panel
 * therefore needs to tell nobody that it was turned.
 */
static int render_width(void *ctx)
{
    K_UNUSED(ctx);
    return drv_display_width();
}

static int render_height(void *ctx)
{
    K_UNUSED(ctx);
    return drv_display_height();
}

/* The cell of the text at the scale the font has right now. */
static int render_cell_width(void *ctx)
{
    K_UNUSED(ctx);
    return (FONT_WIDTH + 1) * drv_display_font_scale();
}

static int render_cell_height(void *ctx)
{
    K_UNUSED(ctx);
    return (FONT_HEIGHT + 2) * drv_display_font_scale();
}

/* While the test picture is up it owns the glass: see s_demo. */
static void render_clear(void *ctx, k_u16_t color)
{
    K_UNUSED(ctx);

    if (!s_demo) {
        (void)drv_display_clear(color);
    }
}

static void render_text(void *ctx, int x, int y, const char *text, k_u16_t color)
{
    K_UNUSED(ctx);

    if (!s_demo) {
        (void)drv_display_text(x, y, text, color);
    }
}

static void render_fill_rect(void *ctx, int x, int y, int w, int h, k_u16_t color)
{
    K_UNUSED(ctx);

    if (!s_demo) {
        drv_display_fill_rect(x, y, w, h, color);
    }
}

static void render_rect(void *ctx, int x, int y, int w, int h, k_u16_t color)
{
    K_UNUSED(ctx);

    if (!s_demo) {
        drv_display_rect(x, y, w, h, color);
    }
}

static void render_line(void *ctx, int x0, int y0, int x1, int y1, k_u16_t color)
{
    K_UNUSED(ctx);

    if (!s_demo) {
        drv_display_line(x0, y0, x1, y1, color);
    }
}

/*
 * The flush goes with the drawing: the framebuffer still holds the test
 * picture and the glass is already showing it, so a message of the console
 * must not reach the panel until the command is done with it.
 */
static void render_flush(void *ctx)
{
    K_UNUSED(ctx);

    if (!s_demo) {
        (void)drv_display_flush();
    }
}

static const struct k_renderer s_renderer = {
    .name = "st7789v2",
    .width = render_width,
    .height = render_height,
    .cell_width = render_cell_width,
    .cell_height = render_cell_height,
    .clear = render_clear,
    .text = render_text,
    .fill_rect = render_fill_rect,
    .rect = render_rect,
    .line = render_line,
    .flush = render_flush,
    .ctx = NULL,
};

static int drv_display_init(void)
{
    gpio_config_t outputs = {
        .pin_bit_mask = (1ULL << PIN_LCD_DC) | (1ULL << PIN_LCD_CS) | (1ULL << PIN_LCD_RST) |
                        (1ULL << PIN_LCD_BL),
        .mode = GPIO_MODE_OUTPUT,
    };

    /*
     * The lock of the panel exists before anything is written to it: the
     * console of the board and the commands of the shell both draw.
     */
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateRecursiveMutex();
        if (s_lock == NULL) {
            kerror("display: the lock of the panel cannot be made");
            return -1;
        }
    }

    if (gpio_config(&outputs) != ESP_OK) {
        kerror("display: cannot configure the GPIOs");
        return -1;
    }

    if (s_chunk == NULL) {
        s_chunk = (uint8_t *)heap_caps_malloc(LCD_CHUNK_SIZE, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (s_chunk == NULL) {
            kerror("display: cannot allocate the DMA chunk");
            return -1;
        }
    }

    gpio_set_level(PIN_LCD_CS, 1);
    gpio_set_level(PIN_LCD_RST, 1);
    gpio_set_level(PIN_LCD_BL, 1);

    spi_bus_config_t bus = {
        .mosi_io_num = PIN_LCD_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = PIN_LCD_CLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_WIDTH * LCD_HEIGHT * 2,
    };

    if (spi_bus_initialize(LCD_SPI_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK) {
        kerror("display: cannot initialise the SPI bus");
        return -2;
    }

    spi_device_interface_config_t dev = {
        .clock_speed_hz = LCD_HZ,
        .mode = 0,
        .spics_io_num = -1, /* the chip select is driven by the CPU */
        .queue_size = 1,
    };

    if (spi_bus_add_device(LCD_SPI_HOST, &dev, &s_dev) != ESP_OK) {
        kerror("display: cannot add the SPI device");
        return -3;
    }

    s_fb = heap_caps_malloc(LCD_WIDTH * LCD_HEIGHT * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    if (s_fb == NULL) {
        /*
         * No PSRAM: fall back to the internal heap. MALLOC_CAP_8BIT keeps
         * the frame off the exec-only IRAM region, where the stores of the
         * drawing code would fault.
         */
        s_fb = heap_caps_malloc(LCD_WIDTH * LCD_HEIGHT * sizeof(uint16_t),
                                MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (s_fb == NULL) {
        kerror("display: no memory for the framebuffer");
        return -4;
    }

    lcd_init_panel();
    lcd_draw_test_pattern();

    s_initialised = true;

    /*
     * The console of the shell may draw from now on. A panel that did not
     * come up registers nothing: the board still boots and the serial port
     * still shows the dialogue.
     */
    k_render_register(&s_renderer);

    return 0;
}

static int drv_display_check(void)
{
    if (!s_initialised || s_fb == NULL) {
        return -1;
    }

    return 0;
}

static const char *drv_display_detail(void)
{
    static char buf[48];

    if (s_fb == NULL) {
        return "no framebuffer";
    }

    snprintf(buf, sizeof(buf), "%dx%d, fb %u KB", LCD_WIDTH, LCD_HEIGHT,
             (unsigned)(LCD_WIDTH * LCD_HEIGHT * 2 / 1024));
    return buf;
}

/* --- the commands of the panel --- */

/*
 * The test picture: the graphics of the driver in a form a person can
 * check with their eyes — a frame, the three colours a pixel is made of,
 * the diagonals that make a wrong turn plain to see, and the colour bars
 * along the bottom. The picture is drawn and sent under one hold of the
 * lock, so a redraw that is under way cannot leave a row of the dialogue
 * in the middle of it.
 */
static void display_demo_picture(void)
{
    static const uint16_t palette[8] = {0xF800, 0xFC00, 0xFFE0, 0x07E0,
                                        0x07FF, 0x001F, 0xF81F, 0xFFFF};
    int w;
    int h;
    int cell;
    int i;

    display_lock();

    w = drv_display_width();
    h = drv_display_height();
    cell = ((w < h) ? w : h) / 8;

    if (cell < 4) {
        cell = 4;
    }

    drv_display_rect(0, 0, w, h, 0xFFFF);

    /* red, green, blue */
    drv_display_fill_rect(cell / 2, cell / 2, cell, cell, 0xF800);
    drv_display_fill_rect(cell * 5 / 2, cell / 2, cell, cell, 0x07E0);
    drv_display_fill_rect(cell * 7 / 2, cell / 2, cell, cell, 0x001F);

    /* the diagonals: a turn of the picture that went wrong is plain here */
    drv_display_line(0, 0, w - 1, h - 1, 0xFFFF);
    drv_display_line(w - 1, 0, 0, h - 1, 0xFFFF);

    /* the colour bars along the bottom */
    for (i = 0; i < 8; i++) {
        int x0 = i * w / 8;
        int x1 = (i + 1) * w / 8;

        drv_display_fill_rect(x0 + 1, h - cell - 1, x1 - x0 - 2, cell, palette[i]);
    }

    (void)drv_display_flush();

    display_unlock();
}

/*
 * The offset of the visible area of the panel, the turn of the picture and
 * the test picture of the graphics:
 *
 *   display                        what the panel shows right now
 *   display <x> <y>                the offset of the visible area
 *   display rotate <0|90|180|270>  the picture the other way round
 *   display invert [on|off]        the colors: a panel may show a negative
 *   display draw [seconds]         a test picture for a few seconds
 *
 * The command belongs to the panel and not to the console of the shell:
 * the offset, the turn and the inversion are properties of this glass. The
 * dialogue follows the panel by itself - the console asks the renderer for
 * the size every time it draws and notices a new shape on its own.
 */
static int cmd_display(int argc, char **argv)
{
    int x = 0;
    int y = 0;

    if (argc > 1 && strcmp(argv[1], "rotate") == 0) {
        char *end = NULL;
        long degrees;

        if (argc < 3) {
            kshell_printf("usage: display rotate <0|90|180|270>\n");
            return KSHELL_OK;
        }

        degrees = strtol(argv[2], &end, 10);
        if (end == argv[2] || *end != '\0' || (degrees % 90) != 0) {
            kshell_printf("display: the turn has to be one of 0, 90, 180, 270\n");
            return KSHELL_OK;
        }

        drv_display_set_rotation((int)(degrees / 90));

        kshell_printf("display rotation: %d, picture %dx%d\n", drv_display_rotation() * 90,
                      drv_display_width(), drv_display_height());
        return KSHELL_OK;
    }

    if (argc > 1 && strcmp(argv[1], "invert") == 0) {
        bool inverted = drv_display_inverted();

        if (argc > 2) {
            if (strcmp(argv[2], "on") == 0) {
                inverted = true;
            } else if (strcmp(argv[2], "off") == 0) {
                inverted = false;
            } else {
                kshell_printf("usage: display invert [on|off]\n");
                return KSHELL_OK;
            }
        } else {
            inverted = !inverted;
        }

        drv_display_set_inverted(inverted);
        kshell_printf("display inversion: %s\n", inverted ? "on" : "off");
        return KSHELL_OK;
    }

    if (argc > 1 && strcmp(argv[1], "draw") == 0) {
        long seconds = 6;

        if (argc > 2) {
            char *end = NULL;

            seconds = strtol(argv[2], &end, 10);
            if (end == argv[2] || *end != '\0' || seconds < 0 || seconds > 60) {
                kshell_printf("usage: display draw [0..60 seconds]\n");
                return KSHELL_OK;
            }
        }

        /*
         * The picture takes the glass for as long as the command runs: the
         * flag says so before the picture is drawn, so a redraw that is
         * already under way is dropped (see s_demo).
         */
        s_demo = true;
        display_demo_picture();

        if (seconds > 0) {
            k_sched_sleep_ms((k_u32_t)seconds * 1000u);
        }

        s_demo = false;
        return KSHELL_OK;
    }

    drv_display_get_offset(&x, &y);

    if (argc > 1) {
        char *end = NULL;
        long value = strtol(argv[1], &end, 10);

        if (end == argv[1] || *end != '\0') {
            kshell_printf("usage: display [<x> <y>] | rotate <0|90|180|270> | invert [on|off] | "
                          "draw [seconds]\n");
            return KSHELL_OK;
        }

        x = (int)value;
        y = (argc > 2) ? (int)strtol(argv[2], NULL, 10) : y;

        drv_display_set_offset(x, y);
    }

    kshell_printf("display offset: x=%d y=%d\n", x, y);
    kshell_printf("display rotation: %d, picture %dx%d\n", drv_display_rotation() * 90,
                  drv_display_width(), drv_display_height());

    return KSHELL_OK;
}

/* --- the systems of /etc (ADR 0021) --- */

/*
 * The colours of the dialogue, from a theme and the console's own inversion.
 * The panel's inversion is a command of the glass (INVON/INVOFF) and is not
 * a colour of the console: a light theme on an inverted panel is a dark
 * picture, and the two settings are read apart.
 */
static bool apply_theme(const char *theme, bool invert)
{
    k_u16_t background;
    k_u16_t foreground;
    k_u16_t current;

    if (strcmp(theme, "dark") == 0) {
        background = 0x0000;
        foreground = 0xFFFF;
        current = 0x07E0;
    } else if (strcmp(theme, "light") == 0) {
        background = 0xFFFF;
        foreground = 0x0000;
        current = 0x001F;
    } else {
        return false;
    }

    if (invert) {
        k_u16_t swap = background;

        background = foreground;
        foreground = swap;
    }

    tft_console_set_colors(background, foreground, current);

    return true;
}

/*
 * `/etc/display`: the turn, the inversion of the glass, the brightness and the
 * theme of the console. The order is the boot's: this runs before the first
 * frame, so the panel shows the picture the file asks for and not a portrait
 * that is turned under the eyes of a person.
 */
static void apply_display(const char *system, const struct settings_table *table)
{
    int degrees = settings_number(table, "rotation", 0, 0, 270);
    bool invert = settings_flag(table, "invert", drv_display_inverted());
    int brightness = settings_number(table, "brightness", 100, 0, 100);
    const char *theme = settings_value(table, "theme", "dark");

    K_UNUSED(system);

    if (degrees % 90 != 0) {
        kwarn("display: rotation %d is not one of 0, 90, 180, 270; the default 0 is used", degrees);
        degrees = 0;
    }
    drv_display_set_rotation(degrees / 90);
    drv_display_set_inverted(invert);

    /*
     * The backlight of this panel is one pin: on or off, with no duty cycle
     * to dim it. A value below the full one is kept in the file for a panel
     * that can, and this one says once that it cannot.
     */
    if (brightness != 100) {
        kwarn("display: brightness %d is kept, the backlight of this panel has no dimming",
              brightness);
    }

    if (!apply_theme(theme, false)) {
        kwarn("display: theme '%s' is not dark or light; the default dark is used", theme);
        (void)apply_theme("dark", false);
    }

    kinfo("display: rotation %d, invert %d, brightness %d, theme %s", drv_display_rotation() * 90,
          drv_display_inverted() ? 1 : 0, brightness, theme);
}

/* `/etc/font`: the scale of the 5x7 font, the cap of the dialogue, and the
 * line gap of the picture of another machine. */
static void apply_font(const char *system, const struct settings_table *table)
{
    int scale = settings_number(table, "scale", 1, 1, 2);
    int columns = settings_number(table, "columns", 0, 0, 99);
    int rows = settings_number(table, "rows", 0, 0, 99);
    int line_gap = settings_number(table, "line_gap", 0, 0, 4);

    K_UNUSED(system);

    drv_display_set_font_scale(scale);
    tft_console_set_cells(columns, rows);

    /*
     * The cell of this panel is the 5x7 font with the spacing of the console:
     * it has no gap between two lines to give, so the value of the screen of
     * a PC is kept in the file and reported once.
     */
    if (line_gap != 0) {
        kwarn("font: line_gap %d is kept, the cell of this panel has no gap", line_gap);
    }

    kinfo("font: scale %d, columns %d, rows %d (0 is the whole picture)", scale, columns, rows);
}

/* `/etc/console`: the colours of the dialogue, the same picture as the theme
 * of the display; the console file wins because it is read after it. */
static void apply_console(const char *system, const struct settings_table *table)
{
    const char *theme = settings_value(table, "theme", "dark");
    bool invert = settings_flag(table, "invert", false);

    K_UNUSED(system);

    if (!apply_theme(theme, invert)) {
        kwarn("console: theme '%s' is not dark or light; the default dark is used", theme);
        (void)apply_theme("dark", invert);
    }

    kinfo("console: theme %s, invert %d", theme, invert ? 1 : 0);
}

static const struct settings_system s_display_system = {
    .name = "display",
    .apply = apply_display,
};

static const struct settings_system s_font_system = {
    .name = "font",
    .apply = apply_font,
};

static const struct settings_system s_console_system = {
    .name = "console",
    .apply = apply_console,
};

static const struct kmod s_display_module = {
    .name = "display",
    .desc = "ST7789v2 135x240 TFT",
    .init = drv_display_init,
    .check = drv_display_check,
    .detail = drv_display_detail,
};

int drv_display_register(void)
{
    int rc = kmod_register(&s_display_module);

    /*
     * The command is there even when the panel did not come up: the offset
     * and the turn still answer, they simply have no glass to move.
     */
    kshell_register("display", "the offset, the turn and the colors of the picture", cmd_display);

    /* The three systems of /etc that this machine can honour (ADR 0021).
     * They are registered here, before the boot has a filesystem, so that
     * the load after the mount finds them. */
    if (settings_register(&s_display_system) != SETTINGS_OK ||
        settings_register(&s_font_system) != SETTINGS_OK ||
        settings_register(&s_console_system) != SETTINGS_OK) {
        kwarn("display: the systems of /etc are not registered");
    }

    return rc;
}

/* --- the text on the screen --- */

int drv_display_clear(uint16_t color)
{
    k_size_t i;
    k_size_t count = (k_size_t)LCD_WIDTH * LCD_HEIGHT;

    if (s_fb == NULL) {
        return -1;
    }

    display_lock();

    for (i = 0; i < count; i++) {
        s_fb[i] = color;
    }

    display_unlock();

    return 0;
}

int drv_display_text(int x, int y, const char *text, uint16_t color)
{
    struct fb_view view;
    int cursor = x;
    int scale;

    if (s_fb == NULL || text == NULL) {
        return -1;
    }

    display_lock();
    display_view(&view);

    /* The scale is read under the lock: `font.scale` of /etc may be set by
     * the console while this task draws. */
    scale = s_font_scale;

    while (*text != '\0') {
        const uint8_t *glyph = font_glyph(*text);
        int column;
        int row;

        if (cursor + FONT_WIDTH * scale > fb_view_width(&view)) {
            break; /* the line is full */
        }

        if (y + FONT_HEIGHT * scale > fb_view_height(&view)) {
            break; /* the picture is full */
        }

        for (column = 0; column < FONT_WIDTH; column++) {
            uint8_t bits = glyph[column];

            for (row = 0; row < FONT_HEIGHT; row++) {
                if ((bits & (1u << row)) != 0) {
                    /* A pixel of the glyph is a square of the scale, and the
                     * set bits go through the turn of the picture. */
                    fb_view_fill_rect(&view, cursor + column * scale, y + row * scale, scale, scale,
                                      color);
                }
            }
        }

        cursor += (FONT_WIDTH + 1) * scale;
        text++;
    }

    display_unlock();

    return 0;
}

int drv_display_flush(void)
{
    if (s_fb == NULL) {
        return -1;
    }

    /*
     * The whole transfer is one hold of the lock: the window and the
     * pixels that follow it belong together, and the offset of the image
     * must not change in the middle of the two.
     */
    display_lock();
    lcd_flush();
    display_unlock();

    return 0;
}

void drv_display_set_offset(int x, int y)
{
    display_lock();
    s_offset_x = x;
    s_offset_y = y;
    display_unlock();
}

void drv_display_get_offset(int *x, int *y)
{
    display_lock();

    if (x != NULL) {
        *x = s_offset_x;
    }
    if (y != NULL) {
        *y = s_offset_y;
    }

    display_unlock();
}

/* --- the picture as its viewer sees it --- */

int drv_display_width(void)
{
    struct fb_view view;

    display_lock();
    display_view(&view);
    display_unlock();

    return fb_view_width(&view);
}

int drv_display_height(void)
{
    struct fb_view view;

    display_lock();
    display_view(&view);
    display_unlock();

    return fb_view_height(&view);
}

void drv_display_set_rotation(int rotation)
{
    display_lock();
    s_rotation = ((rotation % 4) + 4) % 4; /* -90 is the third quarter turn */
    display_unlock();
}

void drv_display_set_font_scale(int scale)
{
    display_lock();

    if (scale < 1) {
        scale = 1;
    }
    if (scale > 2) {
        scale = 2;
    }

    s_font_scale = scale;
    display_unlock();
}

int drv_display_font_scale(void)
{
    int scale;

    display_lock();
    scale = s_font_scale;
    display_unlock();

    return scale;
}

int drv_display_rotation(void)
{
    int rotation;

    display_lock();
    rotation = s_rotation;
    display_unlock();

    return rotation;
}

void drv_display_set_inverted(bool inverted)
{
    display_lock();

    /* A panel that did not come up has no controller to talk to: the
     * command is registered anyway, so that a person can try it, and a
     * NULL here used to be a crash inside the driver of the SPI. */
    if (s_dev != NULL) {
        lcd_write_command(inverted ? 0x21 : 0x20); /* INVON / INVOFF */
    }

    s_inverted = inverted;
    display_unlock();
}

bool drv_display_inverted(void)
{
    bool inverted;

    display_lock();
    inverted = s_inverted;
    display_unlock();

    return inverted;
}

void drv_display_pixel(int x, int y, uint16_t color)
{
    struct fb_view view;

    if (s_fb == NULL) {
        return;
    }

    display_lock();
    display_view(&view);
    fb_view_pixel(&view, x, y, color);
    display_unlock();
}

void drv_display_fill_rect(int x, int y, int w, int h, uint16_t color)
{
    struct fb_view view;

    if (s_fb == NULL) {
        return;
    }

    display_lock();
    display_view(&view);
    fb_view_fill_rect(&view, x, y, w, h, color);
    display_unlock();
}

void drv_display_rect(int x, int y, int w, int h, uint16_t color)
{
    struct fb_view view;

    if (s_fb == NULL) {
        return;
    }

    display_lock();
    display_view(&view);
    fb_view_rect(&view, x, y, w, h, color);
    display_unlock();
}

void drv_display_line(int x0, int y0, int x1, int y1, uint16_t color)
{
    struct fb_view view;

    if (s_fb == NULL) {
        return;
    }

    display_lock();
    display_view(&view);
    fb_view_line(&view, x0, y0, x1, y1, color);
    display_unlock();
}
