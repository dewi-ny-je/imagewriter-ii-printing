/*
 * ppmtoiw2.c - convert a PPM (P6) or PGM (P5) image to ImageWriter II data
 *
 * For testing without CUPS, and for printing images straight to the serial
 * port:  ppmtoiw2 -r 160x144 page.ppm > /dev/ttyAMA0
 *
 * The image is taken as already scaled to the chosen resolution.
 */
#include "iw2.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int read_token(FILE *f)
{
  int c, v = 0;
  do {
    c = fgetc(f);
    if (c == '#')
      while (c != '\n' && c != EOF) c = fgetc(f);
  } while (c == ' ' || c == '\t' || c == '\n' || c == '\r');
  if (c < '0' || c > '9') return -1;
  while (c >= '0' && c <= '9') {
    v = v * 10 + (c - '0');
    c = fgetc(f);
  }
  return v; /* the single whitespace after the token is consumed */
}

static void usage(const char *p)
{
  fprintf(stderr,
          "Usage: %s [options] [image.ppm|image.pgm] > out\n"
          "  -r HxV      resolution, H in 72 80 96 107 120 136 144 160, V in 72 144 (160x144)\n"
          "  -b N        bands per colour block (9 = 1 inch)\n"
          "  -k N        backlash take-up in 1/144 inch (4)\n"
          "  -m          monochrome (black ribbon)\n"
          "  -d METHOD   fs, atkinson or ordered (fs)\n"
          "  -g GAMMA    >1 lightens (1.0)\n"
          "  -K PCT      black generation percent (100)\n"
          "  -l INCHES   page length (default: image height)\n"
          "  -B          bidirectional printing\n"
          "  -F          end page with form feed instead of exact feed\n",
          p);
}

int main(int argc, char *argv[])
{
  iw2_config cfg;
  iw2_stats st = {0};
  double page_in = 0;
  int ch;
  FILE *in = stdin;

  iw2_config_defaults(&cfg);
  while ((ch = getopt(argc, argv, "r:b:k:md:g:K:l:BFh")) != -1) {
    switch (ch) {
    case 'r':
      if (sscanf(optarg, "%dx%d", &cfg.hdpi, &cfg.vdpi) != 2) { usage(argv[0]); return 2; }
      break;
    case 'b': cfg.block_bands = atoi(optarg); break;
    case 'k': cfg.backlash = atoi(optarg); break;
    case 'm': cfg.color = 0; break;
    case 'd':
      if (!strcmp(optarg, "atkinson")) cfg.dither = IW2_DITHER_ATKINSON;
      else if (!strcmp(optarg, "ordered")) cfg.dither = IW2_DITHER_ORDERED;
      else if (!strcmp(optarg, "fs")) cfg.dither = IW2_DITHER_FS;
      else { usage(argv[0]); return 2; }
      break;
    case 'g': cfg.gamma = atof(optarg); break;
    case 'K': cfg.black_gen = atof(optarg) / 100.0; break;
    case 'l': page_in = atof(optarg); break;
    case 'B': cfg.bidirectional = 1; break;
    case 'F': cfg.use_formfeed = 1; break;
    default: usage(argv[0]); return 2;
    }
  }
  const char *e = iw2_config_check(&cfg);
  if (e) { fprintf(stderr, "%s\n", e); return 2; }
  if (optind < argc && !(in = fopen(argv[optind], "rb"))) { perror(argv[optind]); return 1; }

  char magic[2];
  if (fread(magic, 1, 2, in) != 2 || magic[0] != 'P' || (magic[1] != '6' && magic[1] != '5')) {
    fprintf(stderr, "input must be binary PPM (P6) or PGM (P5)\n");
    return 1;
  }
  int channels = magic[1] == '6' ? 3 : 1;
  int w = read_token(in), h = read_token(in), maxv = read_token(in);
  if (w <= 0 || h <= 0 || maxv != 255) {
    fprintf(stderr, "unsupported image header (need 8-bit)\n");
    return 1;
  }

  int page_len = page_in > 0 ? (int)(page_in * 144 + 0.5) : h * (144 / cfg.vdpi);
  uint8_t *row = malloc((size_t)w * channels);
  iw2_job_begin(stdout, &cfg);
  iw2_page *pg = iw2_page_begin(stdout, &cfg, w, h, page_len, &st);
  if (!row || !pg) { fprintf(stderr, "out of memory\n"); return 1; }
  for (int y = 0; y < h; y++) {
    if (fread(row, (size_t)channels, (size_t)w, in) != (size_t)w) {
      fprintf(stderr, "short image data at row %d\n", y);
      break;
    }
    iw2_page_add_row(pg, row, channels);
  }
  iw2_page_end(pg);
  fprintf(stderr, "%ld bytes, %ld passes, %ld ink changes, %ld reverse feeds\n", st.bytes,
          st.passes, st.color_switches, st.reverse_feeds);
  free(row);
  return 0;
}
