/*
 * iw2.h - Apple ImageWriter II colour-block raster encoder
 *
 * Turns 8-bit RGB or greyscale raster rows into ImageWriter II escape
 * sequences. Colour pages are printed in blocks: every ink is printed over
 * a whole block of bands, then the paper is reversed to the block start and
 * the next ink is printed. Inks go from light to dark (yellow, magenta,
 * cyan, black) so the darker inks contaminate the lighter ribbon bands less.
 */
#ifndef IW2_H
#define IW2_H

#include <stdio.h>
#include <stdint.h>

/* Plane indices, in print order (light to dark). */
enum { IW2_Y = 0, IW2_M = 1, IW2_C = 2, IW2_K = 3, IW2_NPLANES = 4 };

enum iw2_dither { IW2_DITHER_FS = 0, IW2_DITHER_ATKINSON = 1, IW2_DITHER_ORDERED = 2 };

typedef struct {
  int hdpi;          /* 72, 80, 96, 107, 120, 136, 144, 160 */
  int vdpi;          /* 72 or 144 */
  int color;         /* 1 = four-colour ribbon, 0 = black only */
  int block_bands;   /* bands (8 pins each) per colour block, >= 1 */
  int backlash;      /* extra reverse travel in 1/144 in, taken up forward */
  int bidirectional; /* 0 = left-to-right only (better registration) */
  int dither;        /* enum iw2_dither */
  double gamma;      /* > 1 lightens (dot-gain compensation), 1 = linear */
  double black_gen;  /* 0..1, share of grey component moved to black ink */
  int use_formfeed;  /* 1 = end page with FF, 0 = feed the exact page length */
} iw2_config;

typedef struct {
  /* statistics, for logging and tests */
  long bytes;
  long passes;
  long reverse_feeds;
  long color_switches;
} iw2_stats;

typedef struct iw2_page iw2_page;

void iw2_config_defaults(iw2_config *cfg);

/* Validate a config. Returns NULL if fine, otherwise a static error string. */
const char *iw2_config_check(const iw2_config *cfg);

/* Emit job prologue (reset, uni/bidirectional). */
void iw2_job_begin(FILE *out, const iw2_config *cfg);

/*
 * Start a page of width x height pixels at the configured resolution.
 * page_len_144 is the physical page length in 1/144 inch (form length).
 */
iw2_page *iw2_page_begin(FILE *out, const iw2_config *cfg, int width, int height,
                         int page_len_144, iw2_stats *stats);

/* Add one raster row. channels = 3 (RGB, 0 = no light) or 1 (grey, 0 = black). */
int iw2_page_add_row(iw2_page *pg, const uint8_t *row, int channels);

/* Flush remaining rows, feed to the end of the page, free the page. */
void iw2_page_end(iw2_page *pg);

#endif
