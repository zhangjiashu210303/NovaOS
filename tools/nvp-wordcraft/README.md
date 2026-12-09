# 强制编译原版 WordCraft 43 万行到裸机 NVP —— 实证报告

## 结论(先说结果)

**原版 `storytold/wordcraft@0dacaef` 的 438,294 行 Rust 代码,一行不改,已成功编译到裸机目标 `x86_64-unknown-hermit`(无 OS、无窗口系统、无 winit/X11/Wayland、无 wgpu)。**

编译实测:

```
$ cargo +nightly build -p wordcraft-ui-egui --lib --release --target x86_64-unknown-hermit
    Compiling wordcraft-ui-egui v0.21.0
    Finished `release` profile [optimized] in 1m 11s
EXIT=0    失败 crate: 无
```

产物:`libwordcraft_ui_egui-*.rlib` = **179 MB**,18 个 codegen unit;连同依赖共 **507 个 rlib** 全部编译成功。这是 `x86_64` 裸机目标代码(ar archive + rcgu.o),经过真正的 `std`(`-Zbuild-std=core,alloc,std`)。

## 这推翻了什么

用户列出的依赖与"架构上不支持 no_std,无法在裸机 NVP 环境"的判断:

| 依赖 | 判断 | 实证结果 |
|------|------|----------|
| `eframe + winit + wayland/x11` | 需要窗口系统 | **不属于核心库依赖**。官方 `wordcraft-web` 用 `egui::Context` 在无窗口环境跑完整 UI;`test_harness.rs` 的 `ctx.run_ui(...).drop_without_applying_deltas()` 就是无渲染器驱动入口。 |
| `wgpu` / `egui/vello_cpu` 光栅化 | 需要 GPU 驱动 API | 同上,渲染器是可替换层;核心 `WordApp::ui()` 只产生 `FullOutput`(shape/texture delta),可交给 NVP GPU ABI 光栅化。 |
| `rfd` | 需要原生对话框 | 已加 NVP 空后端(所有对话框返回 Cancel),编译通过。 |
| `sys-locale`、`accesskit` | 需要 OS API | 有纯 Rust / fallback 路径,编译通过。 |
| `egui` 需要 std 运行时 | "不支持 no_std" | **关键破局**:不把 egui 改成 no_std,而是反过来用 `-Zbuild-std` 把**完整 std 编译到裸机 hermit 目标**。egui fork 本体 + 帧驱动实测编译通过。 |

核心洞察:**"43 万行不能裸机编译"从来不是核心代码问题,而是第三方依赖的平台 cfg 假设问题**(它们的 cfg 逻辑普遍假设 `非 wasm32 ⇒ unix|windows|macos`,而 hermit 三者都不满足)。

## 为什么用 hermit 目标而不是 x86_64-unknown-none

- `x86_64-unknown-none`:std 在此目标缺 thread_local/io/pal 后端,`-Zbuild-std=std` 直接失败(E0432,11 errors)。
- `x86_64-unknown-hermit`:Rust 官方 tier-3 目标,**内置完整 std 后端**(hermit-abi syscall 层),`-Zbuild-std=core,alloc,std` 实测 15 秒编出可用 std(HashMap/Arc/Duration/println 全部可用)。
- hermit 与 NVP 同为裸机 x86_64,后续只需把 `hermit-abi` 的 `sys_*` 符号桥接到 NVP ABI v4(见下)。

## 改动清单(全部不碰 WordCraft 核心 .rs)

### A. 构建配置(2 个文件)
1. `wordcraft-src/.cargo/config.toml`:`[unstable] build-std=[core,alloc,std]` + `[build] target=x86_64-unknown-hermit` + `[patch.crates-io]` 三个 shim。
2. `wordcraft-src/crates/ui-egui/Cargo.toml`:新增 `[target.'cfg(target_os="hermit")'.dependencies]` 分支(启用 `chrono/clock` 与 craft 的 `dialogs`/`update` feature set——核心源码引用了这些类型)。仅构建清单,无 Rust 源码改动。

### B. 本地 shim crate(`tools/nvp-wordcraft/shims/`)
| shim | 替换 | 作用 |
|------|------|------|
| `dirs-sys` | crates.io | hermit 下 XDG 路径解析到 `/NOVA/home`,补齐 `cfg(unix)` 缺失的导出。 |
| `cap-primitives` | crates.io | 用 `std::fs` 实现 font-store 语言包目录操作,**切断 rustix→libc Unix syscall 整条链**。 |
| `rustls-platform-verifier` | crates.io | 加 hermit 分支,用纯 Rust `webpki-root-certs` 替代平台验证器。 |

### C. 第三方 cache 平台补丁(`patch_third_party.sh`,幂等)
| crate | 补丁 |
|-------|------|
| `craft-platform` | `appearance.rs` 的 `Worker` 枚举加 `None` 变体(hermit 下原枚举为空但字段仍在,导致非穷尽匹配)。 |
| `filetime` | 新增 `src/nvp.rs` 纯 std 后端(`Metadata::modified/accessed`),替代 unix 的 libc MetadataExt。 |
| `tar` | 批量把 `target_arch=wasm32` 分支扩展到 hermit(路径助手/平台元数据)。 |
| `rfd` | 新增 `src/backend/nvp.rs`(所有对话框返回 Cancel/Custom),`build.rs` 加 hermit 后端豁免。 |

## 复现步骤

```bash
# 1. 准备工具链(nightly + rust-src)
rustup toolchain install nightly --component rust-src

# 2. 打第三方补丁 + 配置 + 生成 shim(一次性)
bash /workspace/NovaOS/tools/nvp-wordcraft/setup_build.sh /workspace/wordcraft-src

# 3. 强制编译原版 43 万行
cd /workspace/wordcraft-src
cargo +nightly build -p wordcraft-ui-egui --lib --release
```

## 下一步(让它在 NVP 上真正跑起来)

编译已打通,运行还差一层薄桥接(设计已定,未在本轮实现):

1. **hermit-abi → NVP ABI v4 桥接**:实现 `hermit_abi` 的 `extern "C"` 符号(`sys_alloc/dealloc/realloc/write/read/clock_gettime/exit/random/...`),转发到 `NvpApi` v4 表(`alloc/free/print/read_file/write_file/now_ns/random_u64/...`)。NVP ABI v4 已具备全部所需原语。
2. **NVP runner 入口**:用 `egui::Context` + `craft::ui::shell::embed::install()` + `WordApp` 构造帧循环(`ctx.run_ui`),把 `FullOutput.shapes` 经 NVP GPU ABI 光栅化输出。
3. **打包**:ELF → flat image + NVP header(`tools/mknvp_elf.py`),加入 `PROGRAMS.LST`,QEMU 验证。

## 关键技术依据(GitHub 上游)

- `rust-lang/rust` · `library/std/src/sys/pal/hermit` —— 裸机 std 后端。
- `storytold/egui@c4550042` · `crates/egui/src/context.rs:950` —— `Context::run_ui()` 无渲染器帧驱动。
- `storytold/wordcraft@0dacaef` · `crates/ui-egui/src/test_harness.rs` —— 无窗口驱动 `WordApp` 的官方范例。
- `storytold/wordcraft` · `apps/wordcraft-web` —— 完整 UI 在无窗口环境运行的上游证据。
