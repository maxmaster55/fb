/*
 * test_draw.c - minimal, GPU-free QNX Screen test app.
 *
 * Draws a moving colored rectangle on a bouncing-ball pattern using only
 * plain software rendering (screen_fill) - no EGL, no GLES, no V3D. Use
 * this to validate that:
 *   1. Screen itself is compositing correctly in this guest
 *      (graphics-headless.conf / graphics-virtual-display.conf), and
 *   2. fb_guest -> fb_host successfully captures and displays it.
 *
 * Build: qcc -Vgcc_ntoaarch64le -o test_draw test_draw.c -lscreen
 * Run:   /proc/boot/test_draw &
 *        /proc/boot/fb_guest &     (in the guest)
 *        fb_host                   (on the host)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <screen/screen.h>

static volatile int g_running = 1;

static void on_signal(int sig) { (void)sig; g_running = 0; }

int main(void)
{
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    screen_context_t ctx;
    if (screen_create_context(&ctx, SCREEN_APPLICATION_CONTEXT) != 0) {
        perror("screen_create_context");
        return 1;
    }

    screen_window_t win;
    if (screen_create_window(&win, ctx) != 0) {
        perror("screen_create_window");
        return 1;
    }

    int format = SCREEN_FORMAT_RGBA8888;
    screen_set_window_property_iv(win, SCREEN_PROPERTY_FORMAT, &format);

    int usage = SCREEN_USAGE_WRITE | SCREEN_USAGE_NATIVE;
    screen_set_window_property_iv(win, SCREEN_PROPERTY_USAGE, &usage);

    /* Let Screen tell us the actual display/window size rather than
     * hardcoding it - matches the "no recompiling for a new panel" spirit
     * of fb_guest/fb_host. */
    int size[2] = { 0, 0 };
    screen_get_window_property_iv(win, SCREEN_PROPERTY_SIZE, size);
    if (size[0] <= 0 || size[1] <= 0) {
        /* Fallback if the window doesn't report a size before buffers
         * exist on this build - 1280x768 matches your detected display,
         * adjust if needed. */
        size[0] = 1280;
        size[1] = 768;
        screen_set_window_property_iv(win, SCREEN_PROPERTY_SIZE, size);
    }
    int width = size[0], height = size[1];

    int zorder = 0;
    screen_set_window_property_iv(win, SCREEN_PROPERTY_ZORDER, &zorder);
    int visible = 1;
    screen_set_window_property_iv(win, SCREEN_PROPERTY_VISIBLE, &visible);

    if (screen_create_window_buffers(win, 2) != 0) {
        perror("screen_create_window_buffers");
        return 1;
    }

    fprintf(stderr, "test_draw: running at %dx%d, drawing...\n", width, height);

    int box_w = width / 8, box_h = height / 8;
    int x = 0, y = height / 2 - box_h / 2;
    int dx = 6;
    int hue = 0;

    while (g_running) {
        screen_buffer_t buf;
        screen_get_window_property_pv(win, SCREEN_PROPERTY_RENDER_BUFFERS, (void **)&buf);

        /* Clear to a dark background */
        int bg_color = 0x101820;
        int clear_rect[4] = { 0, 0, width, height };
        screen_fill(ctx, buf, (const int[]){
            SCREEN_BLIT_COLOR, bg_color,
            SCREEN_BLIT_END
        });
        /* screen_fill fills the whole buffer by default if no rect props
         * are given; if your SDK version requires an explicit rect, use:
         * screen_fill(ctx, buf, (const int[]){ SCREEN_BLIT_COLOR, bg_color,
         *   SCREEN_BLIT_DESTINATION_X, 0, SCREEN_BLIT_DESTINATION_Y, 0,
         *   SCREEN_BLIT_DESTINATION_WIDTH, width,
         *   SCREEN_BLIT_DESTINATION_HEIGHT, height, SCREEN_BLIT_END }); */
        (void)clear_rect;

        /* Bounce the box left/right */
        x += dx;
        if (x + box_w >= width || x <= 0) {
            dx = -dx;
            hue = (hue + 60) % 360;
        }

        /* Simple hue -> RGB cycle so you can visually confirm motion +
         * color changes made it all the way through capture/display */
        int r, g, b;
        switch ((hue / 60) % 6) {
            case 0: r = 255; g = (hue % 60) * 255 / 60; b = 0; break;
            case 1: r = 255 - (hue % 60) * 255 / 60; g = 255; b = 0; break;
            case 2: r = 0; g = 255; b = (hue % 60) * 255 / 60; break;
            case 3: r = 0; g = 255 - (hue % 60) * 255 / 60; b = 255; break;
            case 4: r = (hue % 60) * 255 / 60; g = 0; b = 255; break;
            default: r = 255; g = 0; b = 255 - (hue % 60) * 255 / 60; break;
        }
        int box_color = (r << 16) | (g << 8) | b;

        screen_fill(ctx, buf, (const int[]){
            SCREEN_BLIT_COLOR, box_color,
            SCREEN_BLIT_DESTINATION_X, x,
            SCREEN_BLIT_DESTINATION_Y, y,
            SCREEN_BLIT_DESTINATION_WIDTH, box_w,
            SCREEN_BLIT_DESTINATION_HEIGHT, box_h,
            SCREEN_BLIT_END
        });

        int dirty[4] = { 0, 0, width, height };
        screen_post_window(win, buf, 1, dirty, 0);

        usleep(33000); /* ~30 fps */
    }

    screen_destroy_window(win);
    screen_destroy_context(ctx);
    return 0;
}