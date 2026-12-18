/* 直接向目标窗口投递 X 事件，绕开 XTest/焦点问题，用于验证应用的事件链路。 */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static Window find_named(Display *dpy, Window window, const char *needle, int depth) {
  char *name = NULL;
  if (XFetchName(dpy, window, &name) && name) {
    int match = strstr(name, needle) != NULL;
    if (match) { XFree(name); return window; }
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

static void send_click(Display *dpy, Window w, int x, int y) {
  XEvent ev;
  /* 先送一次移动，让组件进入 hover 状态（真实输入总会先移动） */
  memset(&ev, 0, sizeof(ev));
  ev.xmotion.type = MotionNotify;
  ev.xmotion.window = w;
  ev.xmotion.root = RootWindow(dpy, DefaultScreen(dpy));
  ev.xmotion.x = x;
  ev.xmotion.y = y;
  ev.xmotion.x_root = x;
  ev.xmotion.y_root = y;
  ev.xmotion.same_screen = True;
  XSendEvent(dpy, w, True, PointerMotionMask, &ev);
  XFlush(dpy);
  usleep(60000);

  memset(&ev, 0, sizeof(ev));
  ev.xbutton.window = w;
  ev.xbutton.root = RootWindow(dpy, DefaultScreen(dpy));
  ev.xbutton.subwindow = None;
  ev.xbutton.time = CurrentTime;
  ev.xbutton.x = x;
  ev.xbutton.y = y;
  ev.xbutton.x_root = x;
  ev.xbutton.y_root = y;
  ev.xbutton.state = 0;
  ev.xbutton.button = Button1;

  ev.type = ButtonPress;
  ev.xbutton.same_screen = True;
  XSendEvent(dpy, w, True, ButtonPressMask, &ev);
  XFlush(dpy);
  usleep(60000);

  ev.type = ButtonRelease;
  XSendEvent(dpy, w, True, ButtonReleaseMask, &ev);
  XFlush(dpy);
  usleep(120000);
}

static void send_key(Display *dpy, Window w, KeyCode kc, int shift) {
  XEvent ev;
  memset(&ev, 0, sizeof(ev));
  ev.xkey.window = w;
  ev.xkey.root = RootWindow(dpy, DefaultScreen(dpy));
  ev.xkey.subwindow = None;
  ev.xkey.time = CurrentTime;
  ev.xkey.x = 10;
  ev.xkey.y = 10;
  ev.xkey.x_root = 10;
  ev.xkey.y_root = 10;
  ev.xkey.state = shift ? ShiftMask : 0;
  ev.xkey.keycode = kc;
  ev.xkey.same_screen = True;

  ev.type = KeyPress;
  XSendEvent(dpy, w, True, KeyPressMask, &ev);
  XFlush(dpy);
  usleep(40000);
  ev.type = KeyRelease;
  XSendEvent(dpy, w, True, KeyReleaseMask, &ev);
  XFlush(dpy);
  usleep(60000);
}

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: xsend click X Y | xsend type TEXT | xsend key NAME\n");
    return 1;
  }
  Display *dpy = XOpenDisplay(NULL);
  if (!dpy) { fprintf(stderr, "no display\n"); return 2; }
  Window w = 0;
  const char *envwin = getenv("XSEND_WIN");
  if (envwin && *envwin) {
    w = (Window)strtoul(envwin, NULL, 0);
  }
  if (!w) {
    w = find_named(dpy, RootWindow(dpy, DefaultScreen(dpy)), "OpenClaw", 4);
  }
  if (!w) { fprintf(stderr, "window not found\n"); return 3; }
  fprintf(stderr, "target 0x%lx\n", w);

  if (strcmp(argv[1], "click") == 0 && argc >= 4) {
    send_click(dpy, w, atoi(argv[2]), atoi(argv[3]));
  }
  else if (strcmp(argv[1], "type") == 0 && argc >= 3) {
    for (const char *p = argv[2]; *p; p++) {
      char name[2] = {*p, 0};
      KeySym ks = *p == ' ' ? XK_space : XStringToKeysym(name);
      if (ks == NoSymbol) continue;
      KeyCode kc = XKeysymToKeycode(dpy, ks);
      if (!kc) continue;
      send_key(dpy, w, kc, (*p >= 'A' && *p <= 'Z'));
    }
  }
  else if (strcmp(argv[1], "key") == 0 && argc >= 3) {
    KeySym ks = XStringToKeysym(argv[2]);
    if (ks == NoSymbol) { fprintf(stderr, "bad keysym\n"); return 4; }
    KeyCode kc = XKeysymToKeycode(dpy, ks);
    if (!kc) { fprintf(stderr, "no keycode\n"); return 5; }
    send_key(dpy, w, kc, 0);
  }
  XSync(dpy, False);
  XCloseDisplay(dpy);
  return 0;
}
