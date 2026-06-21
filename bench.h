#pragma once
#include "display.h"

/* Measure RGB565 encoding throughput (no display required) */
void bench_encode(int w, int h, int nrep);

/* Measure end-to-end frame time: encode + display write */
void bench_display(usbmon_t *m, int nframes);
