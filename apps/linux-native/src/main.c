/* OpenClaw 原生壳：BUI(C) + Blender 风格控件，不依赖 WebKit。
 *
 * 页面：聊天、设置。顶部状态条实时反映网关 /healthz、/readyz。
 * 网关探测在后台线程做 HTTP GET，UI 线程用定时器读取结果。
 *
 * SPDX-License-Identifier: GPL-3.0-or-later */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/time.h>

#include "BUI_kit.h"
#include "GPU_raster.h"

#define DEFAULT_GATEWAY "127.0.0.1:18789"
#define PROBE_INTERVAL_S 3
#define FONT_FAMILY "OpenClaw CJK"

/* pack 的 side：0 上、1 下、2 左、3 右 */
#define SIDE_TOP 0
#define SIDE_LEFT 2
/* fill 位掩码：1 横向撑满，2 纵向撑满 */
#define FILL_X 1
#define FILL_Y 2
#define FILL_BOTH 3

/* ---------- 字体 ---------- */

/* Android 自带 Noto Sans CJK，但 BUI 默认只在 Linux 桌面目录找字体，
 * 而且默认字体没有中文字形。这里直接把系统字体注册进 BUI。 */
static int load_cjk_font(void)
{
  static const char *const candidates[] = {
      "/system/fonts/NotoSansCJK-Regular.ttc",
      "/system/fonts/NotoSansSC-Regular.otf",
      "/system/fonts/NotoSansCJKsc-Regular.otf",
      "/data/data/com.termux/files/usr/share/fonts/TTF/NotoSansCJK-Regular.ttc",
  };

  for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
    FILE *f = fopen(candidates[i], "rb");
    if (!f) {
      continue;
    }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0) {
      fclose(f);
      continue;
    }
    unsigned char *buf = (unsigned char *)malloc((size_t)len);
    if (!buf) {
      fclose(f);
      continue;
    }
    size_t got = fread(buf, 1, (size_t)len, f);
    fclose(f);
    if (got != (size_t)len) {
      free(buf);
      continue;
    }
    int ok = BUI_text_add_font(FONT_FAMILY, 0, buf, (int)len);
    free(buf);
    if (ok) {
      BK_set_font(FONT_FAMILY);
      return 1;
    }
  }
  return 0;
}

/* ---------- 网关探测 ---------- */

/* 1 健康/就绪，2 有响应但非 200，3 不可达，0 未知 */
static volatile int g_health = 0;
static volatile int g_ready = 0;
static char g_gateway[128] = DEFAULT_GATEWAY;
static pthread_mutex_t g_gw_lock = PTHREAD_MUTEX_INITIALIZER;

/* 向 host:port 发一个最简单的 HTTP GET，返回状态码；失败返回 -1。 */
static int http_status(const char *host, int port, const char *path, int timeout_ms)
{
  char portbuf[16];
  snprintf(portbuf, sizeof(portbuf), "%d", port);

  struct addrinfo hints, *res = NULL;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host, portbuf, &hints, &res) != 0 || !res) {
    return -1;
  }

  int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
  if (fd < 0) {
    freeaddrinfo(res);
    return -1;
  }

  struct timeval tv = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
    close(fd);
    freeaddrinfo(res);
    return -1;
  }
  freeaddrinfo(res);

  char req[256];
  int n = snprintf(req, sizeof(req),
                   "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n", path, host);
  if (send(fd, req, (size_t)n, 0) != n) {
    close(fd);
    return -1;
  }

  char buf[256];
  ssize_t got = recv(fd, buf, sizeof(buf) - 1, 0);
  close(fd);
  if (got <= 0) {
    return -1;
  }
  buf[got] = '\0';

  const char *sp = strchr(buf, ' '); /* "HTTP/1.1 200 OK" */
  return sp ? atoi(sp + 1) : -1;
}

/* 拆 "host:port"，缺省端口 18789。 */
static void split_gateway(const char *spec, char *r_host, size_t hostlen, int *r_port)
{
  const char *colon = strrchr(spec, ':');
  if (colon && colon != spec) {
    size_t len = (size_t)(colon - spec);
    if (len >= hostlen) {
      len = hostlen - 1;
    }
    memcpy(r_host, spec, len);
    r_host[len] = '\0';
    *r_port = atoi(colon + 1);
    if (*r_port <= 0) {
      *r_port = 18789;
    }
  }
  else {
    snprintf(r_host, hostlen, "%s", spec);
    *r_port = 18789;
  }
}

static void *probe_thread(void *arg)
{
  (void)arg;
  for (;;) {
    char spec[128];
    pthread_mutex_lock(&g_gw_lock);
    snprintf(spec, sizeof(spec), "%s", g_gateway);
    pthread_mutex_unlock(&g_gw_lock);

    char host[128];
    int port = 18789;
    split_gateway(spec, host, sizeof(host), &port);

    int h = http_status(host, port, "/healthz", 1500);
    int r = h == 200 ? http_status(host, port, "/readyz", 1500) : -1;

    g_health = h == 200 ? 1 : (h < 0 ? 3 : 2);
    g_ready = r == 200 ? 1 : (r < 0 ? 3 : 2);

    sleep(PROBE_INTERVAL_S);
  }
  return NULL;
}

/* ---------- UI ---------- */

static BKWindow *g_win;
static BKNode *g_root;
static BKNode *g_status_label;
static BKNode *g_gateway_label;
static BKNode *g_chat_col;
static BKNode *g_input;
static BKNode *g_page_chat;
static BKNode *g_page_settings;
static BKNode *g_gw_field;
static BKNode *g_settings_note;
static BKNode *g_tab_chat;
static BKNode *g_tab_settings;
static BKNode *g_send;

/* 加入父节点并设置 pack 布局。 */
static BKNode *pack(BKNode *parent, BKNode *child, int side, int expand, int fill)
{
  BK_node_add(parent, child, -1);
  BK_geom_set_manager(child, BK_GEOM_PACK);
  BK_geom_set(child, "side", side);
  BK_geom_set(child, "expand", expand);
  BK_geom_set(child, "fill", fill);
  return child;
}

static BKNode *make_label(const char *text)
{
  BKNode *l = BK_node_new("label");
  BK_set_str(l, "text", text);
  return l;
}

static BKNode *make_button(const char *text, int width)
{
  BKNode *b = BK_node_new("button");
  BK_set_str(b, "text", text);
  BK_geom_set(b, "reqwidth", width);
  return b;
}

static void add_line(const char *text)
{
  BKNode *line = make_label(text);
  pack(g_chat_col, line, SIDE_TOP, 0, FILL_X);
  BK_geom_set(line, "pady0", 4);
  BK_node_relayout(g_root);
}

static void send_current(void)
{
  const char *text = BK_get_str(g_input, "value");
  if (!text || !*text) {
    return;
  }
  char line[1024];
  snprintf(line, sizeof(line), "你：%s", text);
  add_line(line);

  /* 原生壳还没有接入网关客户端（CLI 未构建时可连的网关也不存在），
   * 如实提示，而不是伪造一条回复。 */
  add_line("   · 未连接网关，消息未发送");

  BK_set_str(g_input, "value", "");
  BK_node_invalidate(g_input);
}

static void show_page(int page)
{
  /* 页面切换用真实的增删：BUI 的 "visible" 只影响绘制，不参与 pack 布局。 */
  BKNode *want = page == 0 ? g_page_chat : g_page_settings;
  BKNode *other = page == 0 ? g_page_settings : g_page_chat;

  BK_node_remove(g_root, other);
  BK_node_remove(g_root, want);

  /* root 顺序：顶栏、标签栏、页面、底栏 —— 页面插在索引 2 */
  BK_node_add(g_root, want, 2);

  BK_geom_set_manager(want, BK_GEOM_PACK);
  BK_geom_set(want, "side", SIDE_TOP);
  BK_geom_set(want, "expand", 1);
  BK_geom_set(want, "fill", FILL_BOTH);

  BK_node_relayout(g_root);
}

static void refresh_status(void)
{
  const int health = g_health;
  const int ready = g_ready;
  const char *text;

  if (health == 1 && ready == 1) {
    text = "● 网关已连接";
  }
  else if (health == 1) {
    text = "● 网关运行中（未就绪）";
  }
  else if (health == 3) {
    text = "○ 网关未连接";
  }
  else {
    text = "○ 网关状态未知";
  }
  BK_set_str(g_status_label, "text", text);

  char host[128];
  int port = 18789;
  pthread_mutex_lock(&g_gw_lock);
  split_gateway(g_gateway, host, sizeof(host), &port);
  pthread_mutex_unlock(&g_gw_lock);

  char buf[200];
  snprintf(buf, sizeof(buf), "网关 %s:%d", host, port);
  BK_set_str(g_gateway_label, "text", buf);

  BK_node_invalidate(g_status_label);
  BK_node_invalidate(g_gateway_label);
}

static void on_event(void *data, BKNode *node, int kind, void *ref, double a, double b)
{
  (void)data;
  (void)ref;
  (void)a;
  (void)b;

  if (getenv("OC_DEBUG")) {
    fprintf(stderr, "[ev] kind=%d node=%s\n", kind,
            node ? (BK_node_type(node) ? BK_node_type(node) : "?") : "null");
  }

  if (kind == BK_EV_CLICK) {    if (node == g_send) {
      send_current();
    }
    else if (node == g_tab_chat) {
      show_page(0);
    }
    else if (node == g_tab_settings) {
      show_page(1);
    }
  }
  else if (kind == BK_EV_SUBMIT) {
    send_current();
  }
  else if (kind == BK_EV_CHANGE && node == g_gw_field) {
    const char *v = BK_get_str(g_gw_field, "value");
    if (v && *v) {
      pthread_mutex_lock(&g_gw_lock);
      snprintf(g_gateway, sizeof(g_gateway), "%s", v);
      pthread_mutex_unlock(&g_gw_lock);
      BK_set_str(g_settings_note, "text", "已保存，正在重新探测…");
      BK_node_invalidate(g_settings_note);
    }
  }
}

static void on_timer(void *data, BKWindow *win, int id)
{
  (void)data;
  (void)id;
  refresh_status();
  BK_window_timer(win, 1000);
}

static void build_ui(void)
{
  g_root = BK_node_new("frame");
  BK_set_num(g_root, "padding", 0);

  /* 顶栏：标题 + 状态 */
  BKNode *head = pack(g_root, BK_node_new("frame"), SIDE_TOP, 0, FILL_X);
  BK_set_num(head, "padding", 8);
  pack(head, make_label("OpenClaw"), SIDE_LEFT, 0, 0);
  g_status_label = pack(head, make_label("○ 网关状态未知"), SIDE_LEFT, 1, 0);

  /* 标签栏 */
  BKNode *tabs = pack(g_root, BK_node_new("frame"), SIDE_TOP, 0, FILL_X);
  BK_set_num(tabs, "padding", 6);
  g_tab_chat = pack(tabs, make_button("聊天", 88), SIDE_LEFT, 0, 0);
  g_tab_settings = pack(tabs, make_button("设置", 88), SIDE_LEFT, 0, 0);

  /* 聊天页 */
  g_page_chat = pack(g_root, BK_node_new("frame"), SIDE_TOP, 1, FILL_BOTH);
  BK_set_num(g_page_chat, "padding", 8);

  g_chat_col = pack(g_page_chat, BK_node_new("column"), SIDE_TOP, 1, FILL_BOTH);

  BKNode *input_row = pack(g_page_chat, BK_node_new("frame"), SIDE_TOP, 0, FILL_X);
  BK_set_num(input_row, "padding", 4);

  g_input = BK_node_new("text");
  BK_set_str(g_input, "value", "");
  pack(input_row, g_input, SIDE_LEFT, 1, FILL_X);

  g_send = make_button("发送", 88);
  pack(input_row, g_send, SIDE_LEFT, 0, 0);

  /* 设置页 */
  g_page_settings = pack(g_root, BK_node_new("frame"), SIDE_TOP, 1, FILL_BOTH);
  BK_set_num(g_page_settings, "padding", 8);

  pack(g_page_settings, make_label("网关地址（host:port）"), SIDE_TOP, 0, FILL_X);
  g_gw_field = BK_node_new("text");
  BK_set_str(g_gw_field, "value", DEFAULT_GATEWAY);
  pack(g_page_settings, g_gw_field, SIDE_TOP, 0, FILL_X);
  BK_geom_set(g_gw_field, "pady0", 4);

  g_settings_note = pack(g_page_settings, make_label("探测间隔 3 秒；/healthz 与 /readyz 都为 200 才算就绪"),
                         SIDE_TOP, 0, FILL_X);

  /* 底栏 */
  g_gateway_label = pack(g_root, make_label("网关 127.0.0.1:18789"), SIDE_TOP, 0, FILL_X);
  BK_geom_set(g_gateway_label, "pady0", 6);
  BK_geom_set(g_gateway_label, "padx0", 8);
}

int main(void)
{
  BK_set_theme("dark");
  const int has_cjk = load_cjk_font();
  BK_set_font_size(11.0f);

  build_ui();

  add_line("OpenClaw 原生壳 · BUI 渲染，不依赖 WebKit");
  add_line(has_cjk ? "中文字体已加载：Noto Sans CJK" : "警告：未找到中文字体，中文会显示为方块");

  BKContext *ctx = BK_context_new(g_root);
  BKHost host = {0};
  host.emit = on_event;
  BK_context_set_host(ctx, &host);

  show_page(0);

  pthread_t th;
  pthread_create(&th, NULL, probe_thread, NULL);

  if (!BK_window_supported()) {
    fprintf(stderr, "没有可用的窗口系统（需要 X11）\n");
    return 1;
  }

  g_win = BK_window_new(ctx, "OpenClaw", 900, 620);
  if (!g_win) {
    fprintf(stderr, "窗口创建失败\n");
    return 1;
  }

  BKWindowCallbacks cb = {0};
  cb.on_timer = on_timer;
  BK_window_set_callbacks(g_win, &cb);

  BK_window_show(g_win);
  BK_window_timer(g_win, 500);
  BK_window_run();

  return 0;
}
