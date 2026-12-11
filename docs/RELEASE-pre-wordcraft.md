# NovaOS pre — 原版 WordCraft + Argus 任务管理器

这是 NovaOS 的预发布快照。两条主线在这一版合流：

## 1. 原版 WordCraft 作为真正的 NOVAOS 程序运行

- 源码来自 GitHub 上游 [storytold/wordcraft](https://github.com/storytold/wordcraft)，约 **43 万行 Rust**，**未修改任何上游 `.rs`**。
- 不是 PE/EXE、不是 Windows 兼容层：交叉编译到 `x86_64-unknown-hermit`，用 `build-std` 携带真实 Rust 标准库，再封装为 NovaOS 自有 **NVP** 可执行格式（magic `NVOSPRG\x01`，ABI v5，含 `PT_TLS`）。
- 新增的只有一个宿主与光栅化层（`tools/nvp-wordcraft/runner-nvp`）：
  - 建立 headless egui 上下文、安装 craft runtime、构造 `WordApp`；
  - 把 egui 的 `Shape`（矩形/文本/路径/圆/网格/PaintChunk）通过 NVP 绘图 ABI 直接绘制到帧缓冲；
  - 接入键盘输入，形成实时交互循环，`Esc` 返回桌面。
- 运行效果：**真实 ribbon（File / Home / Insert / Draw / Design …）、标尺、文档页、滚动条、状态栏** 全部来自原版代码，不是重绘的仿制品。

```bash
run WCRAFTV5.NVP
```

## 2. Argus 任务管理器

按开源 [Ray-lea/Argus](https://github.com/Ray-lea/Argus) 的信息架构与配色 token 在 NovaOS 上原生实现，拆成三层，UI 与数据源解耦：

| 文件 | 职责 |
| --- | --- |
| `kernel/argus_render.*` | 渲染层：浅/深主题 token、卡片、标签、进度条、折线图、文本裁剪；全部基于 NovaOS GPU 原语，可整体替换后端 |
| `kernel/argus_data.*` | 接口层：`ArgusProvider` / `ArgusSample`，内核后端从 tasking / heap / blockdev / virtio_net / sysmem / timer 采样；UI 不直接依赖内核符号 |
| `kernel/argus.cpp` | 页面与交互：进程、性能、服务、启动、连接、历史、组件、设置、关于 |

数据全部来自真实计数器：调度器 `slices` 差值算 CPU%、内核堆用量、块设备读写字节与次数、网卡收发字节与包数、每核在线状态。无法测量的量显示 `-`，不伪造。

```bash
argus          # 或点击任务栏「监视器」
```

## 3. 同时包含

- 真实存储栈：ATA/ATAPI/软盘 → FAT32（读写/格式化）、NTFS（按簇 in-place 写）、ISO9660、ReFS（只读超级块）、卷管理器与盘符路由。
- 用户态磁盘 I/O：`DISKIO.NVP` 通过 NVP ABI 读写真实卷。
- NVL 动态链接：`load_lib` / `get_export` / `lib_api` / `set_tls`，EXE + NVL 标准包模型。

## 校验

| 项 | 结果 |
| --- | --- |
| WordCraft NVP 启动 | `image=155316797 B relocs=227989 tls=400/688` |
| 首帧 | 1412 shapes（Rect 207 / Text 98 / Mesh 75 / Path 39） |
| 界面 | ribbon、标尺、文档页、状态栏可见 |
| FAT32 写盘 | Linux `mtools` 可读回 NovaOS 写入的文件 |
| NTFS 写盘 | Linux `ntfs-3g` 可读回 `WRITETEST.TXT` |
| 任务结束 | `taskmgr /k <pid>` 后任务状态变为 DEAD |

> 预发布说明：WordCraft 冷启动首帧约 40 秒（字体解压 + 43 万行 UI 首次布局），之后按输入增量重绘。图标字体为私用区字形，NovaOS 位图字库未覆盖，当前以文字标签替代图标。
