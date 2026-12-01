/*
 * iw2.c - Apple ImageWriter II colour-block raster encoder
 *
 * Printer commands used (ImageWriter II):
 *   ESC c          reset
 *   ESC > / ESC <  left-to-right only / bidirectional printing
 *   ESC n N E e q Q p P   horizontal dot pitch 72 80 96 107 120 136 144 160 dpi
 *   ESC T nn       line feed distance, nn/144 inch (01..99)
 *   ESC H nnnn     form length, nnnn/144 inch
 *   ESC f / ESC r  forward / reverse line feeding
 *   ESC K n        ink: 0 black, 1 yellow, 2 magenta, 3 cyan
 *   ESC F nnnn     move head to dot column nnnn
 *   ESC G nnnn ... nnnn graphics bytes, bit 0 = top pin
 *   ESC V nnnn b   repeat graphics byte b nnnn times
 *   CR LF FF
 */
#include "iw2.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define ESC 0x1b
#define RLE_MIN 8 /* ESC V costs 7 bytes, so only runs of 8+ pay off */
#define MAX_CHUNK 9999

struct iw2_page {
  FILE *out;
  iw2_config cfg;
  iw2_stats *stats;
  int width, height, page_len;

  /* geometry */
  int rows_per_band; /* 8 at 72 dpi, 16 at 144 dpi (two interleaved passes) */
  int npass;         /* passes per band: 1 or 2 */
  int ystep;         /* 1/144 inch per raster row: 2 or 1 */
  int block_rows;

  /* block buffer: one byte per pixel per plane, 0 or 1 */
  uint8_t *bits[IW2_NPLANES];
  int plane_any[IW2_NPLANES];
  int block_start_row; /* raster row of the block's first row */
  int block_fill;      /* rows stored in the current block */
  int row_no;          /* raster rows received */

  /* dithering */
  uint8_t lut[256];
  int *err[IW2_NPLANES][3]; /* three error rows, padded by 2 on each side */
  uint8_t *ink[IW2_NPLANES];  /* separated, gamma-corrected ink of current row */

  /* printer state */
  int cur_y;     /* paper position in 1/144 inch from top of form */
  int cur_lf;    /* current ESC T value, 0 = unknown */
  int cur_color; /* current ESC K value, -1 = unknown */
  uint8_t *cols; /* scratch: graphics bytes of one pass */
};

static const int plane_color_code[IW2_NPLANES] = {1, 2, 3, 0}; /* Y M C K */

static const uint8_t bayer8[8][8] = {
  { 0, 32,  8, 40,  2, 34, 10, 42}, {48, 16, 56, 24, 50, 18, 58, 26},
  {12, 44,  4, 36, 14, 46,  6, 38}, {60, 28, 52, 20, 62, 30, 54, 22},
  { 3, 35, 11, 43,  1, 33,  9, 41}, {51, 19, 59, 27, 49, 17, 57, 25},
  {15, 47,  7, 39, 13, 45,  5, 37}, {63, 31, 55, 23, 61, 29, 53, 21},
};

void iw2_config_defaults(iw2_config *cfg)
{
  cfg->hdpi = 160;
  cfg->vdpi = 144;
  cfg->color = 1;
  cfg->block_bands = 9; /* 9 bands x 8/72 in = 1 inch */
  cfg->backlash = 4;
  cfg->bidirectional = 0;
  cfg->dither = IW2_DITHER_FS;
  cfg->gamma = 1.0;
  cfg->black_gen = 1.0;
  cfg->use_formfeed = 0;
}

static int pitch_char(int hdpi)
{
  switch (hdpi) {
  case 72: return 'n';
  case 80: return 'N';
  case 96: return 'E';
  case 107: return 'e';
  case 120: return 'q';
  case 136: return 'Q';
  case 144: return 'p';
  case 160: return 'P';
  default: return 0;
  }
}

const char *iw2_config_check(const iw2_config *cfg)
{
  if (!pitch_char(cfg->hdpi))
    return "unsupported horizontal resolution (72 80 96 107 120 136 144 160)";
  if (cfg->vdpi != 72 && cfg->vdpi != 144)
    return "unsupported vertical resolution (72 or 144)";
  if (cfg->block_bands < 1 || cfg->block_bands > 99)
    return "block size must be 1..99 bands";
  if (cfg->backlash < 0 || cfg->backlash > 99)
    return "backlash must be 0..99 (1/144 in)";
  if (cfg->gamma <= 0.0)
    return "gamma must be > 0";
  if (cfg->black_gen < 0.0 || cfg->black_gen > 1.0)
    return "black generation must be 0..1";
  return NULL;
}

/* ---- low level output ---- */

static void put(iw2_page *pg, const void *buf, size_t n)
{
  fwrite(buf, 1, n, pg->out);
  if (pg->stats) pg->stats->bytes += (long)n;
}

static void putf(iw2_page *pg, const char *fmt, int v)
{
  char buf[16];
  int n = snprintf(buf, sizeof buf, fmt, v);
  put(pg, buf, (size_t)n);
}

static void esc(iw2_page *pg, char c)
{
  char b[2] = {ESC, c};
  put(pg, b, 2);
}

static void line_feeds(iw2_page *pg, int dist)
{
  while (dist > 0) {
    int s = dist > 99 ? 99 : dist;
    if (s != pg->cur_lf) {
      esc(pg, 'T');
      putf(pg, "%02d", s);
      pg->cur_lf = s;
    }
    put(pg, "\n", 1);
    dist -= s;
  }
}

static void move_to(iw2_page *pg, int y)
{
  int d = y - pg->cur_y;
  if (d > 0) {
    line_feeds(pg, d);
  } else if (d < 0) {
    /* Reverse past the target, then approach it going forward, so gear
     * backlash is always taken up in the same direction. */
    int extra = pg->cfg.backlash < y ? pg->cfg.backlash : y; /* never above top of form */
    esc(pg, 'r');
    line_feeds(pg, -d + extra);
    esc(pg, 'f');
    line_feeds(pg, extra);
    if (pg->stats) pg->stats->reverse_feeds++;
  }
  pg->cur_y = y;
}

static void set_color(iw2_page *pg, int code)
{
  if (!pg->cfg.color || code == pg->cur_color) return;
  esc(pg, 'K');
  putf(pg, "%d", code);
  pg->cur_color = code;
  if (pg->stats) pg->stats->color_switches++;
}

static void graphics_literal(iw2_page *pg, const uint8_t *b, int n)
{
  while (n > 0) {
    int s = n > MAX_CHUNK ? MAX_CHUNK : n;
    esc(pg, 'G');
    putf(pg, "%04d", s);
    put(pg, b, (size_t)s);
    b += s;
    n -= s;
  }
}

static void graphics_run(iw2_page *pg, uint8_t v, int n)
{
  while (n > 0) {
    int s = n > MAX_CHUNK ? MAX_CHUNK : n;
    esc(pg, 'V');
    putf(pg, "%04d", s);
    put(pg, &v, 1);
    n -= s;
  }
}

/* Print one pass of graphics bytes, then return the carriage. */
static void emit_pass(iw2_page *pg, const uint8_t *cols, int w)
{
  int first = 0, last = w - 1, i, lit;
  while (first < w && !cols[first]) first++;
  while (last >= first && !cols[last]) last--;
  if (first > last) return;

  if (first > 0) {
    esc(pg, 'F');
    putf(pg, "%04d", first);
  }
  lit = first;
  i = first;
  while (i <= last) {
    int r = 1;
    while (i + r <= last && cols[i + r] == cols[i]) r++;
    if (r >= RLE_MIN) {
      graphics_literal(pg, cols + lit, i - lit);
      graphics_run(pg, cols[i], r);
      i += r;
      lit = i;
    } else {
      i += r;
    }
  }
  graphics_literal(pg, cols + lit, i - lit);
  put(pg, "\r", 1);
  if (pg->stats) pg->stats->passes++;
}

/* ---- block handling ---- */

static void flush_block(iw2_page *pg)
{
  static const int color_order[] = {IW2_Y, IW2_M, IW2_C, IW2_K};
  static const int mono_order[] = {IW2_K};
  const int *order = pg->cfg.color ? color_order : mono_order;
  int norder = pg->cfg.color ? 4 : 1;
  int nbands = (pg->block_fill + pg->rows_per_band - 1) / pg->rows_per_band;
  int w = pg->width;
  /* the head only reaches 8 inches; dots further right are dropped */
  if (w > 8 * pg->cfg.hdpi) w = 8 * pg->cfg.hdpi;

  for (int oi = 0; oi < norder; oi++) {
    int p = order[oi];
    if (!pg->plane_any[p]) continue;
    int color_set = 0;

    for (int band = 0; band < nbands; band++) {
      for (int pass = 0; pass < pg->npass; pass++) {
        int any = 0;
        int r0 = band * pg->rows_per_band + pass; /* row within block */
        memset(pg->cols, 0, (size_t)w);
        for (int pin = 0; pin < 8; pin++) {
          int r = r0 + pin * pg->npass;
          if (r >= pg->block_fill) break;
          const uint8_t *src = pg->bits[p] + (size_t)r * pg->width;
          uint8_t mask = (uint8_t)(1u << pin);
          for (int x = 0; x < w; x++)
            if (src[x]) { pg->cols[x] |= mask; any = 1; }
        }
        if (!any) continue;
        if (!color_set) {
          set_color(pg, plane_color_code[p]);
          color_set = 1;
        }
        move_to(pg, (pg->block_start_row + band * pg->rows_per_band) * pg->ystep + pass);
        emit_pass(pg, pg->cols, w);
      }
    }
  }

  for (int p = 0; p < IW2_NPLANES; p++) {
    if (pg->plane_any[p])
      memset(pg->bits[p], 0, (size_t)pg->block_rows * pg->width);
    pg->plane_any[p] = 0;
  }
  pg->block_start_row += pg->block_fill;
  pg->block_fill = 0;
}

/* ---- separation and dithering ---- */

static void separate(iw2_page *pg, const uint8_t *row, int channels)
{
  int w = pg->width;
  for (int x = 0; x < w; x++) {
    int c, m, y, k;
    if (channels == 3) {
      c = 255 - row[3 * x];
      m = 255 - row[3 * x + 1];
      y = 255 - row[3 * x + 2];
    } else {
      c = m = y = 255 - row[x];
    }
    if (pg->cfg.color) {
      int g = c < m ? c : m;
      if (y < g) g = y;
      k = (int)(g * pg->cfg.black_gen + 0.5);
      c -= k; m -= k; y -= k;
    } else {
      /* luminance-weighted darkness */
      k = (c * 30 + m * 59 + y * 11 + 50) / 100;
      c = m = y = 0;
    }
    pg->ink[IW2_C][x] = pg->lut[c];
    pg->ink[IW2_M][x] = pg->lut[m];
    pg->ink[IW2_Y][x] = pg->lut[y];
    pg->ink[IW2_K][x] = pg->lut[k];
  }
}

static void dither_plane(iw2_page *pg, int p, uint8_t *dst)
{
  int w = pg->width;
  const uint8_t *src = pg->ink[p];
  int any = 0;

  if (pg->cfg.dither == IW2_DITHER_ORDERED) {
    int yy = pg->row_no & 7, off = p * 3;
    for (int x = 0; x < w; x++) {
      int t = bayer8[yy][(x + off) & 7] * 4 + 2;
      dst[x] = src[x] > t;
      any |= dst[x];
    }
  } else {
    int *e0 = pg->err[p][0] + 2, *e1 = pg->err[p][1] + 2, *e2 = pg->err[p][2] + 2;
    int fs = pg->cfg.dither == IW2_DITHER_FS;
    int dir = (fs && (pg->row_no & 1)) ? -1 : 1;
    int x = dir > 0 ? 0 : w - 1;
    for (int n = 0; n < w; n++, x += dir) {
      int v = src[x] + e0[x];
      int on = v >= 128;
      int e = v - (on ? 255 : 0);
      dst[x] = (uint8_t)on;
      any |= on;
      if (fs) {
        e0[x + dir] += e * 7 / 16;
        e1[x - dir] += e * 3 / 16;
        e1[x] += e * 5 / 16;
        e1[x + dir] += e / 16;
      } else { /* Atkinson: 6/8 of the error spread, the rest dropped */
        int q = e / 8;
        e0[x + 1] += q; e0[x + 2] += q;
        e1[x - 1] += q; e1[x] += q; e1[x + 1] += q;
        e2[x] += q;
      }
    }
    /* rotate error rows */
    int *t = pg->err[p][0];
    pg->err[p][0] = pg->err[p][1];
    pg->err[p][1] = pg->err[p][2];
    pg->err[p][2] = t;
    memset(t, 0, sizeof(int) * (size_t)(w + 4));
  }
  if (any) pg->plane_any[p] = 1;
}

/* ---- public API ---- */

void iw2_job_begin(FILE *out, const iw2_config *cfg)
{
  /* If an earlier job was cancelled in the middle of an ESC G count, the
   * printer still expects up to one pass of graphics bytes (at most 1360
   * for a 8.5 in line at 160 dpi). NULs complete it harmlessly (they print
   * no dots and are ignored as text) so the reset below is not swallowed. */
  for (int i = 0; i < 1400; i++) fputc(0, out);
  fputs("\r", out);
  /* Reset, then select print direction. */
  fputc(ESC, out); fputc('c', out);
  fputc(ESC, out); fputc(cfg->bidirectional ? '<' : '>', out);
  fputc(ESC, out); fputc('f', out);
}

iw2_page *iw2_page_begin(FILE *out, const iw2_config *cfg, int width, int height,
                         int page_len_144, iw2_stats *stats)
{
  iw2_page *pg;
  if (iw2_config_check(cfg) || width <= 0 || height <= 0) return NULL;
  pg = calloc(1, sizeof *pg);
  if (!pg) return NULL;
  pg->out = out;
  pg->cfg = *cfg;
  pg->stats = stats;
  pg->width = width;
  pg->height = height;
  pg->page_len = page_len_144;
  pg->npass = cfg->vdpi == 144 ? 2 : 1;
  pg->rows_per_band = 8 * pg->npass;
  pg->ystep = 144 / cfg->vdpi;
  pg->block_rows = cfg->block_bands * pg->rows_per_band;
  pg->cur_lf = 0;
  pg->cur_color = -1;

  for (int p = 0; p < IW2_NPLANES; p++) {
    pg->bits[p] = calloc((size_t)pg->block_rows * width, 1);
    pg->ink[p] = malloc((size_t)width);
    for (int i = 0; i < 3; i++)
      pg->err[p][i] = calloc((size_t)width + 4, sizeof(int));
    if (!pg->bits[p] || !pg->ink[p] || !pg->err[p][0] || !pg->err[p][1] || !pg->err[p][2]) {
      iw2_page_end(pg); /* frees */
      return NULL;
    }
  }
  pg->cols = malloc((size_t)width);
  for (int v = 0; v < 256; v++)
    pg->lut[v] = (uint8_t)lround(255.0 * pow(v / 255.0, cfg->gamma));

  {
    char p = (char)pitch_char(cfg->hdpi);
    esc(pg, p);
  }
  if (cfg->use_formfeed && page_len_144 > 0 && page_len_144 <= 9999) {
    esc(pg, 'H');
    putf(pg, "%04d", page_len_144);
  }
  return pg;
}

int iw2_page_add_row(iw2_page *pg, const uint8_t *row, int channels)
{
  if (pg->row_no >= pg->height) return -1;
  separate(pg, row, channels);
  for (int p = 0; p < IW2_NPLANES; p++) {
    if (!pg->cfg.color && p != IW2_K) continue;
    dither_plane(pg, p, pg->bits[p] + (size_t)pg->block_fill * pg->width);
  }
  pg->block_fill++;
  pg->row_no++;
  if (pg->block_fill == pg->block_rows) flush_block(pg);
  return 0;
}

void iw2_page_end(iw2_page *pg)
{
  if (!pg) return;
  if (pg->cols) { /* fully constructed: finish the page */
    if (pg->block_fill) flush_block(pg);
    if (pg->cfg.use_formfeed) {
      put(pg, "\f", 1);
    } else {
      int end = pg->page_len > 0 ? pg->page_len : pg->height * pg->ystep;
      if (end > pg->cur_y) move_to(pg, end);
    }
    fflush(pg->out);
  }
  for (int p = 0; p < IW2_NPLANES; p++) {
    free(pg->bits[p]);
    free(pg->ink[p]);
    for (int i = 0; i < 3; i++) free(pg->err[p][i]);
  }
  free(pg->cols);
  free(pg);
}
