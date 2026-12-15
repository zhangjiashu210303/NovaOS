# Argus / Arke UI —— egui 复刻（NovaOS 内置应用）

把 GPUI 版 Arke 文件管理器与 Argus 任务管理器的界面，用 egui 逐块复刻，
字体图集走自写 CPU 光栅化器，**图标用原版 SVG 经 resvg 栅格化**，力求配色、
布局、字形逐像素一致。数据读取走真实系统 API：Linux host 分支读 `/proc`，
NovaOS PE 分支调用内核导出的 `nova_proc_count/info` 与 `nova_sys_info`。

## 目录
- `src/argus_app.rs` / `src/bin/argus.rs` —— Argus 进程页（host 出 PNG 验证）
- `src/bin/argus_novaos.rs` —— Argus 的 NovaOS PE32+ 入口（`no_main` + `mainCRTStartup`）
- `src/bin/arke.rs` —— Arke 文件管理器（host 出 PNG）
- `src/data.rs` —— 统一数据源（`/proc` 与 NovaOS ABI 两套后端）
- `src/novaos.rs` —— NovaOS ABI 绑定
- `src/raster.rs` —— CPU 光栅化器（含双线性字体采样修正）
- `src/icons.rs` + `assets/icons/*.svg` —— 原版 Arke SVG 图标
- `src/theme.rs` / `src/argus_theme.rs` —— 逐值移植的配色/布局 token
- `libs/*.def` —— Win32/NovaOS ABI 导入符号（`.lib` 由 `libs/gen.sh` 生成，不入库）

## 在 Linux 上做视觉验证（host 分支，读 /proc）
```bash
cargo +1.100.0 run --bin argus_ui   # -> argus_stage1.png
cargo +1.100.0 run --bin arke_ui    # -> arke_stage2.png
```

## 构建并部署 NovaOS PE32+
需要 `rustup toolchain 1.100.0`（含 `x86_64-pc-windows-msvc` target）、
`lld-link`、`llvm-dlltool`：
```bash
bash build.sh
```
脚本会生成导入库、交叉编译 `ARGUSUI`、并把 `ARGUSUI.EXE` 部署到
`esp/NOVAOS/` 并加入 `PROGRAMS.LST`。在 NovaOS shell 里用
`run ARGUSUI.EXE` 启动。

## QEMU 实机验证
仓库根目录的 `tools/qemu_run_linux.py`：
```bash
python3 tools/qemu_run_linux.py --bios --keys "run ARGUSUI.EXE"
```
（`--bios` 用合并 OVMF `/usr/share/ovmf/OVMF.fd`，内存默认 4096M——内核
预留 1.5 GiB 连续堆，内存不足会报 `heap allocation failed`。）
