#pragma once
#include "canvas.h"

typedef struct module module_t;

struct module {
    int x, y, w, h;  /* set by module_layout */
    int weight;       /* relative height */
    void (*render)(module_t *m, canvas_t *c);
};

/* Assign x=0, y, w=screen_w, h proportional to weight for each module.
 * The last module absorbs any leftover pixels so the screen is fully tiled. */
void module_layout(module_t **mods, int n, int screen_w, int screen_h);
