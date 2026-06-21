#include "module.h"

void module_layout(module_t **mods, int n, int screen_w, int screen_h)
{
    int total_weight = 0;
    for (int i = 0; i < n; i++) total_weight += mods[i]->weight;
    int y = 0;
    for (int i = 0; i < n; i++) {
        mods[i]->x = 0;
        mods[i]->w = screen_w;
        mods[i]->y = y;
        mods[i]->h = (i == n - 1) ? (screen_h - y)
                                   : (mods[i]->weight * screen_h / total_weight);
        y += mods[i]->h;
    }
}
