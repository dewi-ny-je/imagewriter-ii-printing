/*
 * rastertoiw2.c - CUPS raster filter for the Apple ImageWriter II
 *
 * Usage (called by CUPS): rastertoiw2 job user title copies options [file]
 *
 * Accepts 8-bit RGB (colour ribbon) or 8-bit grey (black ribbon) raster and
 * writes ImageWriter II commands to stdout, printing colour in blocks
 * (yellow, magenta, cyan, black) as described in iw2.h.
 */
#include "iw2.h"

#include <cups/cups.h>
#include <cups/ppd.h>
#include <cups/raster.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static volatile sig_atomic_t canceled = 0;

static void on_term(int sig)
{
  (void)sig;
  canceled = 1;
}

/* Look up an option: job options first, then the PPD's marked choice. */
static const char *opt(const char *name, int nopts, cups_option_t *opts, ppd_file_t *ppd)
{
  const char *v = cupsGetOption(name, nopts, opts);
  if (v) return v;
  if (ppd) {
    ppd_choice_t *c = ppdFindMarkedChoice(ppd, name);
    if (c) return c->choice;
  }
  return NULL;
}

static int is_true(const char *v)
{
  return v && (!strcasecmp(v, "true") || !strcasecmp(v, "yes") || !strcasecmp(v, "on") ||
               !strcmp(v, "1"));
}

static void apply_options(iw2_config *cfg, int nopts, cups_option_t *opts, ppd_file_t *ppd)
{
  const char *v;
  if ((v = opt("IW2BlockBands", nopts, opts, ppd))) cfg->block_bands = atoi(v);
  if ((v = opt("IW2Backlash", nopts, opts, ppd))) cfg->backlash = atoi(v);
  if ((v = opt("IW2Bidirectional", nopts, opts, ppd))) cfg->bidirectional = is_true(v);
  if ((v = opt("IW2FormFeed", nopts, opts, ppd))) cfg->use_formfeed = is_true(v);
  if ((v = opt("IW2Gamma", nopts, opts, ppd))) cfg->gamma = atof(v);
  if ((v = opt("IW2BlackGen", nopts, opts, ppd))) cfg->black_gen = atof(v) / 100.0;
  if ((v = opt("IW2Dither", nopts, opts, ppd))) {
    if (!strcasecmp(v, "Atkinson")) cfg->dither = IW2_DITHER_ATKINSON;
    else if (!strcasecmp(v, "Ordered")) cfg->dither = IW2_DITHER_ORDERED;
    else cfg->dither = IW2_DITHER_FS;
  }
}

int main(int argc, char *argv[])
{
  int fd = 0, page = 0;
  cups_raster_t *ras;
  cups_page_header2_t hdr;
  cups_option_t *opts = NULL;
  int nopts;
  ppd_file_t *ppd = NULL;
  iw2_config base;
  const char *err;

  setbuf(stderr, NULL);
  if (argc < 6 || argc > 7) {
    fprintf(stderr, "Usage: %s job user title copies options [file]\n", argv[0]);
    return 1;
  }
  signal(SIGTERM, on_term);

  nopts = cupsParseOptions(argv[5], 0, &opts);
  if (getenv("PPD") && (ppd = ppdOpenFile(getenv("PPD")))) {
    ppdMarkDefaults(ppd);
    cupsMarkOptions(ppd, nopts, opts);
  }

  iw2_config_defaults(&base);
  apply_options(&base, nopts, opts, ppd);

  if (argc == 7 && (fd = open(argv[6], O_RDONLY)) < 0) {
    fprintf(stderr, "ERROR: Unable to open raster file: %s\n", strerror(errno));
    return 1;
  }
  ras = cupsRasterOpen(fd, CUPS_RASTER_READ);

  iw2_job_begin(stdout, &base);

  while (!canceled && cupsRasterReadHeader2(ras, &hdr)) {
    iw2_config cfg = base;
    iw2_stats st = {0};
    int channels;
    uint8_t *line;
    iw2_page *pg;

    switch (hdr.cupsColorSpace) {
    case CUPS_CSPACE_RGB:
    case CUPS_CSPACE_SRGB:
    case CUPS_CSPACE_ADOBERGB:
      channels = 3;
      break;
    case CUPS_CSPACE_W:
    case CUPS_CSPACE_SW:
      channels = 1;
      cfg.color = 0;
      break;
    default:
      fprintf(stderr, "ERROR: Unsupported colour space %d\n", hdr.cupsColorSpace);
      return 1;
    }
    if (hdr.cupsBitsPerColor != 8 || hdr.cupsColorOrder != CUPS_ORDER_CHUNKED) {
      fprintf(stderr, "ERROR: Need 8-bit chunked raster, got %u bits order %d\n",
              hdr.cupsBitsPerColor, hdr.cupsColorOrder);
      return 1;
    }
    cfg.hdpi = (int)hdr.HWResolution[0];
    cfg.vdpi = (int)hdr.HWResolution[1];
    if ((err = iw2_config_check(&cfg))) {
      fprintf(stderr, "ERROR: %s\n", err);
      return 1;
    }

    page++;
    fprintf(stderr, "PAGE: %d %d\n", page, hdr.NumCopies ? (int)hdr.NumCopies : 1);
    fprintf(stderr, "DEBUG: %ux%u px at %dx%d dpi, %s, block %d bands\n", hdr.cupsWidth,
            hdr.cupsHeight, cfg.hdpi, cfg.vdpi, cfg.color ? "colour" : "mono", cfg.block_bands);

    line = malloc(hdr.cupsBytesPerLine);
    pg = iw2_page_begin(stdout, &cfg, (int)hdr.cupsWidth, (int)hdr.cupsHeight,
                        (int)hdr.PageSize[1] * 2, &st);
    if (!line || !pg) {
      fprintf(stderr, "ERROR: Out of memory\n");
      return 1;
    }
    for (unsigned y = 0; y < hdr.cupsHeight && !canceled; y++) {
      if (cupsRasterReadPixels(ras, line, hdr.cupsBytesPerLine) != hdr.cupsBytesPerLine)
        break;
      iw2_page_add_row(pg, line, channels);
      if ((y & 63) == 0)
        fprintf(stderr, "ATTR: job-media-progress=%u\n", y * 100 / hdr.cupsHeight);
    }
    iw2_page_end(pg);
    free(line);
    fprintf(stderr, "DEBUG: page %d: %ld bytes, %ld passes, %ld ink changes, %ld reverse feeds\n",
            page, st.bytes, st.passes, st.color_switches, st.reverse_feeds);
  }

  fflush(stdout);
  cupsRasterClose(ras);
  if (fd) close(fd);
  if (ppd) ppdClose(ppd);
  cupsFreeOptions(nopts, opts);

  if (page == 0) {
    fprintf(stderr, "ERROR: No pages found\n");
    return 1;
  }
  return 0;
}
