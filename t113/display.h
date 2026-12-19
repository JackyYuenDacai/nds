#ifndef T113_DISPLAY_H
#define T113_DISPLAY_H

int display_open(void);
void display_close(void);
void display_begin(int mode);
void display_game_begin(int layout, int allow_native);
void display_present(void);
#if defined(T113_PERF)
unsigned display_reused(void);
#endif
int display_touch(int layout, int swapped, int x, int y, int *dx, int *dy);
void display_draw(const void *pixels, int width, int height, int pitch,
                  int x, int y, int w, int h);

#endif
