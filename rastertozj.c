/*
 * rastertozj.c — CUPS raster filter for iDPRT S2 / CTP500 thermal printers
 *
 * Converts CUPS raster data to the ESC/POS dialect spoken by the iDPRT S2
 * (also sold as the CTP500). The printer has a 384-dot (48 mm) printhead
 * running at 203 DPI and communicates over USB Printer Class.
 *
 * Protocol (reverse-engineered by ThirtyThreeDown Studio et al.):
 *
 *   1. ESC @           (1b 40)         initialize printer
 *   2. GS I <vendor>   (1d 49 f0 19)   start print sequence
 *   3. GS v 0          (1d 76 30 00)   raster bit image (standard ESC/POS)
 *      + width_lo, width_hi            bytes per scanline, little-endian
 *      + height_lo, height_hi          total scanlines, little-endian
 *      + raw 1-bit pixel data          MSB first, 0 = white, 1 = black
 *   4. LF LF LF <end> (0a 0a 0a 9a)   feed + vendor end byte
 *
 * The image is sent as a single raster block per page — no chunking.
 *
 * Build:
 *   make
 *
 * Install (macOS):
 *   sudo make install
 *
 * References:
 *   https://github.com/drbaker171/idprt-s2          — protocol RE (Python)
 *   https://thirtythreedown.com                      — original research
 *   https://github.com/klirichek/zj-58               — related CUPS filter
 *
 * SPDX-License-Identifier: MIT
 */

#include <cups/cups.h>
#include <cups/raster.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ── printer constants ─────────────────────────────────────────────── */

#define PRINTHEAD_PIXELS  384
#define PRINTHEAD_BYTES   (PRINTHEAD_PIXELS / 8)   /* 48 */

/* ── protocol bytes ────────────────────────────────────────────────── */

static const unsigned char CMD_INIT[]       = { 0x1b, 0x40 };
static const unsigned char CMD_START[]      = { 0x1d, 0x49, 0xf0, 0x19 };
static const unsigned char CMD_RASTER[]     = { 0x1d, 0x76, 0x30, 0x00 };
static const unsigned char CMD_END[]        = { 0x0a, 0x0a, 0x0a, 0x9a };

/* ── helpers ───────────────────────────────────────────────────────── */

static volatile int canceled = 0;

static void on_sigterm(int sig) {
    (void)sig;
    canceled = 1;
}

static void emit(const void *data, size_t len) {
    fwrite(data, 1, len, stdout);
}

static void emit_u16le(unsigned int val) {
    unsigned char buf[2] = { val & 0xFF, (val >> 8) & 0xFF };
    emit(buf, 2);
}

/*
 * Send a complete raster image using GS v 0.
 * data must contain (width_bytes * height) bytes.
 */
static void send_raster(const unsigned char *data,
                         unsigned int width_bytes,
                         unsigned int height) {
    if (!height || !width_bytes)
        return;
    emit(CMD_RASTER, sizeof CMD_RASTER);
    emit_u16le(width_bytes);
    emit_u16le(height);
    emit(data, (size_t)width_bytes * height);
}

/* Return non-zero if every byte in buf[0..len) is zero. */
static int line_is_blank(const unsigned char *buf, unsigned int len) {
    unsigned int i;
    for (i = 0; i < len; i++)
        if (buf[i])
            return 0;
    return 1;
}

/* ── main ──────────────────────────────────────────────────────────── */

int main(int argc, char *argv[]) {
    int                  fd = STDIN_FILENO;
    cups_raster_t       *raster = NULL;
    cups_page_header2_t  hdr;
    unsigned char       *linebuf  = NULL;
    unsigned char       *pagebuf  = NULL;
    int                  pages    = 0;
    int                  rc       = EXIT_FAILURE;

    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_sigterm);

    /* ── argument handling (standard CUPS filter interface) ──────── */

    if (argc < 6 || argc > 7) {
        fprintf(stderr,
                "Usage: rastertozj job-id user title copies options [file]\n");
        return EXIT_FAILURE;
    }

    if (argc == 7) {
        fd = open(argv[6], O_RDONLY);
        if (fd < 0) {
            perror("ERROR: Unable to open raster file");
            return EXIT_FAILURE;
        }
    }

    raster = cupsRasterOpen(fd, CUPS_RASTER_READ);
    if (!raster) {
        fprintf(stderr, "ERROR: Could not open raster stream\n");
        goto done;
    }

    /* ── page loop ──────────────────────────────────────────────── */

    while (!canceled && cupsRasterReadHeader2(raster, &hdr)) {

        if (!hdr.cupsHeight || !hdr.cupsBytesPerLine)
            break;

        /* Clamp to printhead width */
        unsigned int width_bytes = (hdr.cupsWidth + 7) / 8;
        if (width_bytes > PRINTHEAD_BYTES)
            width_bytes = PRINTHEAD_BYTES;

        /* (Re)allocate buffers */
        linebuf = realloc(linebuf, hdr.cupsBytesPerLine);
        pagebuf = realloc(pagebuf, (size_t)width_bytes * hdr.cupsHeight);
        if (!linebuf || !pagebuf) {
            fprintf(stderr, "ERROR: Out of memory\n");
            goto done;
        }
        memset(pagebuf, 0, (size_t)width_bytes * hdr.cupsHeight);

        pages++;
        fprintf(stderr, "PAGE: %d %d\n", pages, hdr.NumCopies);

        /* Read entire page into buffer */
        unsigned int row;
        for (row = 0; row < hdr.cupsHeight && !canceled; row++) {
            if (cupsRasterReadPixels(raster, linebuf,
                                     hdr.cupsBytesPerLine) == 0)
                break;
            unsigned int n = width_bytes;
            if (hdr.cupsBytesPerLine < n)
                n = hdr.cupsBytesPerLine;
            memcpy(pagebuf + (size_t)row * width_bytes, linebuf, n);
        }

        unsigned int actual_height = row;

        /* Trim trailing blank scanlines */
        while (actual_height > 0 &&
               line_is_blank(pagebuf + (size_t)(actual_height - 1) * width_bytes,
                             width_bytes))
            actual_height--;

        if (actual_height == 0)
            continue;

        /* Pad blank lines so the print feeds past the cutter.
         * ~203 lines/inch, so 80 lines ≈ 10 mm.  Adjust to taste. */
        #define CUTTER_FEED 80
        unsigned int padded_height = actual_height + CUTTER_FEED;
        pagebuf = realloc(pagebuf, (size_t)width_bytes * padded_height);
        if (!pagebuf) {
            fprintf(stderr, "ERROR: Out of memory (pad)\n");
            goto done;
        }
        memset(pagebuf + (size_t)actual_height * width_bytes, 0,
               (size_t)CUTTER_FEED * width_bytes);
        actual_height = padded_height;

        fprintf(stderr, "INFO: Printing page %d (%u x %u dots)...\n",
                pages, width_bytes * 8, actual_height);

        /* ── send to printer ────────────────────────────────────── */

        emit(CMD_INIT,  sizeof CMD_INIT);       /* ESC @           */
        emit(CMD_START, sizeof CMD_START);       /* vendor start    */
        send_raster(pagebuf, width_bytes,
                    actual_height);              /* GS v 0 + data   */
        emit(CMD_END,   sizeof CMD_END);         /* LF LF LF + end  */
        fflush(stdout);

        fprintf(stderr, "INFO: Page %d complete.\n", pages);
    }

    rc = pages ? EXIT_SUCCESS : EXIT_FAILURE;
    if (!pages)
        fprintf(stderr, "ERROR: No pages found!\n");
    else
        fprintf(stderr, "INFO: Ready to print.\n");

done:
    if (raster)  cupsRasterClose(raster);
    if (fd != STDIN_FILENO) close(fd);
    free(linebuf);
    free(pagebuf);
    return rc;
}
