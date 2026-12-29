#pragma once
#include <stdint.h>

/* Kernel GUI web browser app (callbacks used by kernel/gui/gui.c). */
void browser_open(const char *url);
void browser_draw(int x, int y, int w, int h);
void browser_key(int key);
void browser_click(int mx, int my);
