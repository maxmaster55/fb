/*
 * fb_host.c - hypervisor host-side framebuffer consumer.
 *
 * Attaches to the guest's shared framebuffer via <hyp_shm.h>, and posts
 * each received frame into a QNX Screen window so it displays on the
 * host's physical screen.
 *
 * Polls hdr->frame_seq on a timer rather than relying on pulses, since
 * the shmem vdev's notify mechanism appears to fire only on
 * connect/disconnect rather than per-frame.
 *
 * Build: qcc -Vgcc_ntoaarch64le -o fb_host fb_host.c -lhyp -lscreen
 */

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <hyp_shm.h>
#include <screen/screen.h>

#include "shm_proto.h"

#define FB_PULSE_CODE   _PULSE_CODE_MINAVAIL

static screen_context_t g_screen_ctx;
static screen_window_t  g_win;
static screen_buffer_t  g_win_buf;
static int      g_win_stride;
static uint8_t *g_win_ptr;

static int
screen_display_init(uint32_t width, uint32_t height)
{
    if (screen_create_context(&g_screen_ctx, SCREEN_APPLICATION_CONTEXT) != 0) {
        perror("screen_create_context");
        return -1;
    }
    if (screen_create_window(&g_win, g_screen_ctx) != 0) {
        perror("screen_create_window");
        return -1;
    }

    int format = SCREEN_FORMAT_RGBA8888;
    screen_set_window_property_iv(g_win, SCREEN_PROPERTY_FORMAT, &format);

    int usage = SCREEN_USAGE_WRITE | SCREEN_USAGE_NATIVE;
    screen_set_window_property_iv(g_win, SCREEN_PROPERTY_USAGE, &usage);

    int size[2] = { (int)width, (int)height };
    screen_set_window_property_iv(g_win, SCREEN_PROPERTY_BUFFER_SIZE, size);
    screen_set_window_property_iv(g_win, SCREEN_PROPERTY_SIZE, size);

    int pos[2] = { 0, 0 };
    screen_set_window_property_iv(g_win, SCREEN_PROPERTY_POSITION, pos);

    int zorder = 1000; /* deliberately high, matches host_redscreen */
    screen_set_window_property_iv(g_win, SCREEN_PROPERTY_ZORDER, &zorder);

    int visible = 1;
    screen_set_window_property_iv(g_win, SCREEN_PROPERTY_VISIBLE, &visible);

    if (screen_create_window_buffers(g_win, 1) != 0) {
        perror("screen_create_window_buffers");
        return -1;
    }

    if (screen_get_window_property_pv(g_win, SCREEN_PROPERTY_RENDER_BUFFERS,
                                       (void **)&g_win_buf) != 0) {
        perror("screen_get_window_property_pv(RENDER_BUFFERS)");
        return -1;
    }
    screen_get_buffer_property_iv(g_win_buf, SCREEN_PROPERTY_STRIDE, &g_win_stride);
    screen_get_buffer_property_pv(g_win_buf, SCREEN_PROPERTY_POINTER, (void **)&g_win_ptr);

    fprintf(stderr, "window created: %dx%d, stride=%d, ptr=%p\n",
            width, height, g_win_stride, (void *)g_win_ptr);

    return 0;
}

static void
screen_display_frame(const uint8_t *src, uint32_t width, uint32_t height, uint32_t src_stride)
{
    for (uint32_t y = 0; y < height; y++) {
        memcpy(g_win_ptr + (size_t)y * (uint32_t)g_win_stride,
               src + (size_t)y * src_stride,
               (size_t)width * FB_BPP);
    }

    int dirty_rect[4] = { 0, 0, (int)width, (int)height };
    screen_post_window(g_win, g_win_buf, 1, dirty_rect, 0);
}

int
main(void)
{
    size_t region_size = fb_shm_total_size(FB_MAX_WIDTH, FB_MAX_HEIGHT, FB_BPP);
    unsigned attach_pages = (unsigned)(region_size / SHM_PAGE_SIZE);

    int chid = ChannelCreate(0);
    if (chid == -1) {
        perror("ChannelCreate");
        return 1;
    }

    struct hyp_shm *hsp = hyp_shm_create(0);
    if (hsp == NULL) {
        fprintf(stderr, "hyp_shm_create failed\n");
        return 1;
    }

    int rc = hyp_shm_attach_ext(hsp, FB_REGION_NAME, attach_pages,
                                 chid, -1, FB_PULSE_CODE, NULL,
                                 0600, (gid_t)-1);
    if (rc != 0) {
        fprintf(stderr, "hyp_shm_attach_ext failed: rc=%d\n", rc);
        return 1;
    }

    fprintf(stderr, "attached: name=%s idx=%u size=%u\n",
            hyp_shm_name(hsp), hyp_shm_idx(hsp), hyp_shm_size(hsp));

    volatile struct fb_shm_header *hdr =
        (volatile struct fb_shm_header *)hyp_shm_data(hsp);

    while (hdr->magic != FB_MAGIC) {
        usleep(10000);
    }
    fprintf(stderr, "frame: %ux%u stride=%u format=%u\n",
            hdr->width, hdr->height, hdr->stride, hdr->format);

    if (screen_display_init(hdr->width, hdr->height) != 0) {
        fprintf(stderr, "screen display init failed\n");
        hyp_shm_detach(hsp);
        return 1;
    }

    uint32_t last_seq = (uint32_t)-1;
    uint32_t frame_count = 0;
    for (;;) {
        if (hdr->frame_seq != last_seq) {
            last_seq = hdr->frame_seq;
            uint32_t idx = hdr->front_index;
            hdr->host_reading_index = idx;
            __sync_synchronize();
            uint8_t *frame = (uint8_t *)hdr + hdr->buffer_offset[idx];
            screen_display_frame(frame, hdr->width, hdr->height, hdr->stride);
            __sync_synchronize();
            hdr->host_reading_index = FB_INVALID_INDEX;

            frame_count++;
            if (frame_count % 60 == 0) {
                fprintf(stderr, "displayed %u frames (seq=%u, buf_idx=%u)\n",
                        frame_count, last_seq, idx);
            }
        }
        usleep(15000);
    }

    hyp_shm_detach(hsp);
    return 0;
}