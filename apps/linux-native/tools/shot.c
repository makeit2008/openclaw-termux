#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char channel(unsigned long pixel, unsigned long mask) {
  if (!mask) return 0;
  int shift = 0;
  while (((mask >> shift) & 1UL) == 0) shift++;
  unsigned long max = mask >> shift;
  unsigned long value = (pixel & mask) >> shift;
  return (unsigned char)(max ? value * 255 / max : 0);
}

/* 递归找标题包含 needle 的窗口 */
static Window find_named(Display *dpy, Window window, const char *needle, int depth) {
  char *name = NULL;
  if (XFetchName(dpy, window, &name) && name) {
    int match = strstr(name, needle) != NULL;
    if (match) {
      printf("found 0x%lx %s\n", window, name);
      XFree(name);
      return window;
    }
    XFree(name);
  }
  if (depth <= 0) return 0;
  Window root, parent, *children = NULL;
  unsigned int count = 0;
  if (!XQueryTree(dpy, window, &root, &parent, &children, &count)) return 0;
  Window found = 0;
  for (unsigned int i = 0; i < count && !found; i++) {
    found = find_named(dpy, children[i], needle, depth - 1);
  }
  if (children) XFree(children);
  return found;
}

int main(int argc, char **argv) {
  const char *needle = argc > 1 ? argv[1] : "OpenClaw";
  const char *outpath = argc > 2 ? argv[2] : "shot.ppm";
  Display *dpy = XOpenDisplay(NULL);
  if (!dpy) { fprintf(stderr, "no display\n"); return 2; }
  int screen = DefaultScreen(dpy);
  Window root = RootWindow(dpy, screen);
  Window target = find_named(dpy, root, needle, 4);
  int width = DisplayWidth(dpy, screen);
  int height = DisplayHeight(dpy, screen);
  if (target) {
    XWindowAttributes a;
    if (XGetWindowAttributes(dpy, target, &a)) { width = a.width; height = a.height; }
  } else {
    target = root;
  }
  XImage *image = XGetImage(dpy, target, 0, 0, width, height, AllPlanes, ZPixmap);
  if (!image) { fprintf(stderr, "XGetImage failed\n"); return 3; }
  FILE *out = fopen(outpath, "wb");
  if (!out) return 4;
  fprintf(out, "P6\n%d %d\n255\n", width, height);
  for (int y = 0; y < height; y++) {
    for (int x = 0; x < width; x++) {
      unsigned long p = XGetPixel(image, x, y);
      unsigned char rgb[3] = {channel(p, image->red_mask),
                              channel(p, image->green_mask),
                              channel(p, image->blue_mask)};
      fwrite(rgb, 1, 3, out);
    }
  }
  fclose(out);
  XDestroyImage(image);
  XCloseDisplay(dpy);
  printf("saved %s %dx%d\n", outpath, width, height);
  return 0;
}
