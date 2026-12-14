# NVP — NovaOS Virtual Program 包格式

NVP 是 NovaOS 的单文件应用包：一个 `.NVP` 里同时装着清单、资源和 PE32+ 可执行体，
内核可以直接启动它，不需要解包到磁盘。

```
WORDCRAFT.NVP  5.14 MB
 ├─ 清单 (JSON)      id / 名称 / 版本 / 许可证 / 主题色 / 入口 / 资源列表
 ├─ 资源 doc.md       随包分发的示例文档
 └─ 载荷 WORDCRAFT.EXE  PE32+ x86-64，egui 前端
```

## 1. 文件布局

| 偏移 | 大小 | 字段 |
|---|---|---|
| 0 | 4 | 魔数 `NVP1` |
| 4 | 2 | 格式版本（当前 1） |
| 6 | 2 | 包头长度（64） |
| 8 | 4 | 标志位，bit0 = 载荷是 PE 镜像 |
| 12 | 4 | 载荷偏移 |
| 16 | 4 | 载荷长度 |
| 20 | 4 | 清单偏移 |
| 24 | 4 | 清单长度 |
| 28 | 4 | 资源表偏移（0 表示无资源） |
| 32 | 2 | 资源个数 |
| 34 | 2 | 入口类型（1 = PE32+ x86-64） |
| 36 | 4 | 载荷 CRC-32 |
| 40 | 4 | 清单 CRC-32 |
| 44 | 4 | 文件总长 |
| 48 | 4 | 构建时间（Unix 秒，可为 0） |
| 52 | 12 | 保留 |

资源表紧跟在清单之后，每项 44 字节：

```
char name[32]; u32 offset; u32 length; u32 crc32;
```

`offset` 相对资源表起点，所以包被映射到任意地址都有效。

## 2. 内核侧

`kernel/nvp.cpp` 负责加载，`kernel/pe.cpp` 的 `PeRunImage()` 负责真正的 PE 映射
（`PeRunFile()` 现在只是“取文件 → 调用 PeRunImage”）。

```
run WORDCRAFT.NVP
  nvp: WORDCRAFT.NVP — WordCraft 0.21.0 (payload 5257 KB, 1 resources)
  run: 'WORDCRAFT.NVP' PE32+ image=5276 KB base=0x… entry=0x…
  egui: window 7 ready, api OpenGL (内核) …
```

加载流程：读取（优先走 bootfs 零拷贝）→ 校验魔数 / 段边界 / 两个 CRC →
取出清单与资源表指针 → 调 `PeRunImage()` → 返回后清理。

跑在包里的程序可以读自己的包：

| 导出 | 作用 |
|---|---|
| `nova_nvp_manifest(buf, cap)` | 取清单 JSON，返回完整长度 |
| `nova_nvp_resource(name, buf, cap)` | 取资源，`buf=null` 时只返回长度 |
| `nova_nvp_self()` | 当前包文件名，裸 EXE 时为空串 |

界面因此能显示“包文件名 / 名称 / 版本 / 包 ID”，并直接把 `doc.md` 渲染成文档页。

终端命令：

```
nvp                 列出已安装的包（名称、版本、id）
nvp info <file>     打印包头与完整清单
nvp run <file>      启动包（等价于 run <file>）
```

开始菜单里 `WordCraft`、`GridCraft` 两个磁贴直接指向 NVP；菜单搜索会按过滤后的
可见列表启动（此前按下回车总是启动第一个磁贴，这次一并修掉了）。

## 3. 打包工具

`tools/nvp.py` 是 Python 实现，主机侧可独立使用：

```
python3 tools/nvp.py pack   -m manifest.json -p APP.EXE -r doc.md=doc.md -o APP.NVP
python3 tools/nvp.py info   APP.NVP
python3 tools/nvp.py verify APP.NVP
python3 tools/nvp.py unpack APP.NVP -d out/
python3 tools/nvp.py list   esp/NOVAOS
```

`tools/nvp-rs` 是同一格式的纯 Rust 实现（零第三方依赖），提供 `cargo nvp`
子命令，让 Rust 编译流程直接产出 NVP。两种实现写出的包**字节级一致**。

```
# 编译工具（只需一次）
cargo build --release --manifest-path tools/nvp-rs/Cargo.toml
# 让 cargo 能找到子命令（任选其一）
export PATH="$PWD/tools/nvp-rs/target/release:$PATH"
# 或：cargo install --path tools/nvp-rs

# 方式 1：已有清单 + rustc/linker 产出的 PE32+
cargo nvp pack -m manifest.json -p APP.EXE -r doc.md=doc.md -o APP.NVP

# 方式 2：直接从 Cargo.toml 的 [package] / [package.metadata.nvp] 生成清单
cargo nvp build --manifest-path programs/rustwei/Cargo.toml \
  -p programs/build/RUSTWEI.EXE \
  -o esp/NOVAOS/RUSTWEI.NVP

cargo nvp info   APP.NVP
cargo nvp verify APP.NVP
cargo nvp unpack APP.NVP -d out/
```

`cargo nvp build` 读取 `name` / `version` / `description` / `license` /
`homepage`，并支持在 `Cargo.toml` 里加 `[package.metadata.nvp]` 覆盖或补充：

```toml
[package.metadata.nvp]
id = "nova.myapp"
name = "My App"
version = "1.0.0"
tagline = "用 Rust 写的应用"
color = "#7B61FF"
```

命令行 `--set key=value` 可再覆盖任意顶层字段（可重复）。如果不传 `-p`，
工具会在 `target/<triple>/<profile>/` 下按 crate 名自动寻找刚编译好的 EXE。

`programs/build_rust.bat` 已在链接 `RUSTWEI.EXE` 后自动执行
`cargo nvp build`，同目录产出 `RUSTWEI.NVP`；把该 NVP 复制到
`esp/NOVAOS/` 即可用 `run RUSTWEI.NVP` 启动。

`/workspace/novaos-egui/nvp/build_nvp.py` 驱动五个正式包：版本、许可证、主页从
`/workspace/craft/<app>/Cargo.toml` 的 `[workspace.package]` 直接读，清单与文档一起
打包，输出到 `esp/NOVAOS/`。

## 4. 五个包

| 包 | 名称 | 版本 | 大小 | 主题色 |
|---|---|---|---|---|
| `WORDCRAFT.NVP` | WordCraft | 0.21.0 | 5.14 MB | `#5A9BEB` |
| `GRIDCRAFT.NVP` | GridCraft | 0.20.0 | 5.14 MB | `#46BE82` |
| `DECKCRAFT.NVP` | DeckCraft | 0.20.0 | 5.14 MB | `#F07A1E` |
| `PDFCRAFT.NVP` | PdfCraft | 0.23.1 | 5.14 MB | `#E15050` |
| `PHOTOCRAFT.NVP` | PhotoCraft | 0.24.6 | 5.14 MB | `#BE6EDC` |

五个包在 QEMU 里逐个启动通过：`nvp` 列表、终端 `run`、开始菜单三种入口都能进，
窗口标题、包信息卡、文档页与主题色都与清单一致，`nvp verify` 全部 OK。

## 5. 边界说明

上游五个 craft 应用的 UI crate 依赖 eframe / winit / wgpu / cpal / rfd 以及完整的
std 文件与线程设施，无法交叉编译到 NovaOS 的 PE32+ 沙箱（此前已试过，卡在平台依赖）。
所以包里的载荷是**用移植后的 egui 写的、带各自品牌与文档的应用前端**，不是上游二进制；
包格式、内核加载器、CRC 校验、资源读取、桌面集成都是真实的，换成任何 PE32+ 程序都能装。
