# OpenClaw 原生壳（Termux / Linux）

用 BUI（Blender 的 C 界面库）重写 `apps/linux` 的界面，去掉 WebKit 依赖。
纯 C，CPU 光栅渲染，X11 原生窗口，可编译进 Termux(aarch64/bionic)。

## 1. 现状

- `apps/linux/ui` 是 5293 行 HTML/CSS/JS，跑在 Tauri 的 WebKitGTK 里；Termux 上要靠大量补丁才能编出
  464 MB 的 debug 二进制，启动后还要处理 DMABUF/沙箱/合成器一堆环境变量。
- 本目录的原生壳已经在 Termux 上跑通：编译通过、窗口显示、中文正常、按钮事件与切页验证通过。

## 2. 架构决策

### 2.1 界面：BUI（C）

- 不依赖 WebKit、不依赖 GTK 控件，CPU 光栅，首帧毫秒级。
- 已验证：`libbui_kit.a` 能在 bionic 上编译；X11 host 通过 `dlopen` 加载 `libX11`。
- 中文字形需要显式注册 `/system/fonts/NotoSansCJK-Regular.ttc`
  （BUI 默认字体没有 CJK 字形，且默认只扫描 Linux 桌面字体目录）。

### 2.2 通信：Node 桥，不在 C 里重写网关协议

网关聊天走 WebSocket + 设备认证 V3 握手（nonce / challenge / deviceToken / scopes），
在 C 里重写既复杂又容易和上游协议漂移。做法：

```
┌──────────────┐  NDJSON (unix socket)  ┌──────────────┐  WS  ┌─────────┐
│ BUI 原生 UI  │ ─────────────────────→ │ bridge.mjs   │ ───→ │ Gateway │
│   (C)        │ ←───────────────────── │ (复用 TS 客户端)│ ←─── │ :18789  │
└──────────────┘                        └──────────────┘      └─────────┘
```

- `bridge.mjs` 直接 `import` 仓库里的 `@openclaw/gateway-client`，认证/重连/流式回复全部复用。
- C 侧只处理行分隔 JSON：`{"type":"chat.send","text":"..."}`、
  `{"type":"chat.delta","text":"..."}`、`{"type":"status","gateway":"ready"}`。
- 健康检查不必过桥：C 侧已有线程直接 GET `/healthz`、`/readyz`，用于状态点。

### 2.3 安装 / 更新：复用 CLI

安装运行时、切换 release channel、更新检查都沿用现有 `openclaw` CLI，
原生壳只负责 `<进程> | 日志面板`：拉起 CLI、把 stdout/stderr 流进日志页，进程退出码决定状态。

## 3. 界面与功能对照

| 原 Web UI（apps/linux/ui） | 行数 | 原生壳目标 |
|---|---|---|
| `window-chrome.js/css` 自定义标题栏（拖拽/最小化/最大化/关闭） | 292 | 阶段 2：GTK 无边框 + 自绘标题栏；或先用 WM 边框 |
| `index.html` 欢迎页 / 连接向导（本地、远程 URL、SSH、token/密码） | 310 | 阶段 3：向导页（分步：选本地/远程 → 填地址/凭据 → 连接） |
| 状态面板（status-dot / eyebrow / title / description / activity） | — | 已实现状态条，需补 activity 与详情文案 |
| 操作区（primary-action / edit-connection） | — | 阶段 3 |
| 安装区（channel 下拉 + install-button + install-hint） | — | 阶段 4：下拉 + 按钮 + 进度 |
| 发现（nearby gateways 列表） | — | 阶段 5：后台扫描 + 列表 |
| 安装日志（install-log / log-status） | — | 阶段 4：环形缓冲 + 滚动视图 |
| 更新横幅（update-banner / progress） | — | 阶段 6 |
| 页脚（mode / flavor） | — | 阶段 3 |
| `quickchat.js` 快速聊天（1459 行） | 1459 | 阶段 7：消息流 + 输入框 + 流式增量 |
| `gateways.js` 网关切换（279 行） | 279 | 阶段 8 |

## 4. 代码结构

```
apps/linux-native/
  src/
    main.c        入口、状态机、页面路由
    build.sh      用已构建的 BUI 静态库编译（无需重编 BUI）
  tools/
    shot.c        抓取指定窗口内容为 PPM（验证渲染）
    xsend.c       向窗口投递点击/按键（验证事件链路）
    xdo.c         XTest 版输入注入
```

后续按阶段拆成 `ui_shell.c` / `ui_install.c` / `ui_panel.c` / `ui_chat.c` / `bridge.c` / `logbuf.c`。

## 5. 任务清单

### 阶段 0：已完成
- [x] 验证 BUI 在 Termux/bionic 上可编译、可出窗口
- [x] 注册系统 CJK 字体，中文正常渲染
- [x] pack 布局（`side` 定方向、`fill` 是位掩码、`expand` 分配剩余空间）
- [x] 网关健康探测（后台线程 GET `/healthz`、`/readyz`，3 秒一次）
- [x] 标签页切换（用增删节点实现，`visible` 不参与布局）
- [x] 按钮点击 → 事件回调 → 切页，截图验证

### 阶段 1：工程骨架
- [ ] 按页面拆分源文件，加 `CMakeLists.txt`（`find_package` 或 `add_subdirectory` BUI）
- [ ] 统一日志环形缓冲 `logbuf.c`，供安装日志和桥接日志复用
- [ ] 主题：对齐原 `theme.css` 的色板（用 `BK_theme_set_color` 覆盖 BUI 默认暗色）
- [ ] 去掉调试打印（`OC_DEBUG`），改成 `--verbose` 参数

### 阶段 2：窗口外壳
- [ ] 无边框窗口 + 自绘标题栏（标题、最小化、最大化、关闭）
- [ ] 标题栏拖拽走 `BK_window_wm(win, "pos", ...)`
- [ ] 记住窗口尺寸与位置（写 `~/.config/openclaw/native.json`）
- [ ] 窗口最小尺寸约束 `minsize`

### 阶段 3：连接向导
- [ ] 分步向导：欢迎 → 选本地/远程 → 填参数 → 连接中 → 完成
- [ ] 本地：仅显示将使用的端口
- [ ] 远程：URL / SSH 两种传输 + token / 密码两种认证
- [ ] 输入校验（地址格式、端口范围），错误就地提示
- [ ] 页脚显示 mode（local/remote）与 runtime flavor

### 阶段 4：安装运行时
- [ ] Release channel 下拉（stable / beta / nightly，取现有 channel 常量）
- [ ] 安装按钮：拉起 CLI，日志面板流式显示
- [ ] 进度与失败重试；已有安装时按钮变为「修复」
- [ ] 安装完成后自动进入状态面板

### 阶段 5：主面板与发现
- [ ] 状态面板：状态点、标题、描述、activity 行
- [ ] 主操作按钮（按状态切换：安装 / 启动 / 重试 / 断开）
- [ ] 附近网关扫描（mDNS 或 CLI 的发现接口）→ 列表可点选
- [ ] 编辑连接入口

### 阶段 6：更新
- [ ] 检查更新（复用现有 update CLI）
- [ ] 横幅：标题、说明、进度、忽略

### 阶段 7：快速聊天
- [ ] 消息列表（滚动、自动吸底、按角色区分样式）
- [ ] 输入框 + 发送（Enter 发送，Shift+Enter 换行）
- [ ] 流式增量渲染（`chat.delta` 累加）
- [ ] 会话切换与新建
- [ ] Node 桥 `bridge.mjs`：`chat.send` / `chat.delta` / `chat.done` / `status`

### 阶段 8：网关切换
- [ ] 网关列表（名称、地址、状态、当前标记）
- [ ] 添加 / 删除 / 设为当前
- [ ] 切换后重连桥接

### 阶段 9：打磨
- [ ] 键盘导航与快捷键（Ctrl+Enter 发送、Esc 关闭弹层）
- [ ] 高 DPI 缩放（`Xft.dpi` 已在 BUI 里读取）
- [ ] 托盘图标与菜单（沿用 libayatana-appindicator）
- [ ] 崩溃与断线重连提示
- [ ] 真机触摸验证（合成输入无法模拟触摸焦点）

## 6. 发布形态：独立组件（GPL）

已决定：原生壳**独立发布**，不并入 openclaw 主仓库的发布物。

- 本目录的二进制链接 BUI（GPL-3.0-or-later），整体以 **GPL-3.0-or-later** 分发。
- 与主仓库（MIT）的边界：主仓库只提供 `apps/linux-native/` 源码与构建脚本，
  不打包进任何 MIT 发布物；发布 Release 时单独出包、单独附许可证与源码。
- 需要做的事：
  - [ ] 本目录加 `LICENSE` 指向 GPL-3.0-or-later，并在文件头保留 SPDX 标识
  - [ ] 顶层 `THIRD_PARTY_NOTICES.md` 的补充说明放到本目录，避免污染主仓库许可声明
  - [ ] 发布流水线单独构建本组件（不进主仓库的 Release workflow）
  - [ ] README 明确写出：使用本组件构建的产物为 GPL-3.0，与 MIT 的主程序不合并分发

## 7. 风险与未决

1. **许可证**：见上节，已按独立 GPL 组件处理。
2. **协议漂移**：桥接层依赖 `@openclaw/gateway-client` 的内部导出，
   上游改动会影响 `bridge.mjs`，需要锁版本或加适配层。
3. **BUI 仍是新项目**：`scroll` 等复杂控件在小屏上的行为需要实机验证；
   若关键控件不可用，需要退回自绘或改用 `grid`。
4. **Termux 特有**：无系统 DBus、无 systemd；托盘与自动启动只能降级处理。
