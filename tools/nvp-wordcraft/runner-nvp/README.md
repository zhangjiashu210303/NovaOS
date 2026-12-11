# runner-nvp — 原版 WordCraft 的 NovaOS NVP 宿主

这里存放的是把 **storytold/wordcraft（原版，约 43 万行 Rust）** 作为真正
NOVAOS 程序运行所需的唯一新增代码，不修改任何上游 `.rs`。

| 文件 | 作用 |
| --- | --- |
| `src/main.rs` | 建立 headless egui Context，安装 craft runtime，构造 `WordApp`，跑真实帧循环并把键盘输入转成 egui 事件 |
| `src/raster.rs` | 把 egui 的 `Shape`（Rect / Text / Path / Circle / Mesh / PaintChunk）通过 NVP ABI v3 绘图原语光栅化到屏幕 |
| `Cargo.toml` | 以 workspace 依赖引用 `wordcraft-ui-egui` / `wordcraft-engine` / `wordcraft-doc` / `craft`，不复制、不改写 |
| `link.ld` | hermit ELF 链接脚本（入口不依赖 C 运行时） |

## 构建

```bash
# 1. 取得原版源码（任一克隆方式）
git clone https://github.com/storytold/wordcraft /workspace/wordcraft-src
cd /workspace/wordcraft-src

# 2. 把本目录复制进 workspace，并加入 workspace.members
cp -r /workspace/NovaOS/tools/nvp-wordcraft/runner-nvp .
#    在 wordcraft 根 Cargo.toml 的 [workspace] members 中加入 "runner-nvp"

# 3. 用 build-std 构建 hermit 目标
export RUSTFLAGS="-C link-arg=-T$PWD/runner-nvp/link.ld -C link-arg=--build-id=none \
  -C link-arg=-znostart-stop-gc -C relocation-model=pic -C code-model=small -C no-redzone=yes"
cargo +nightly build -p runner-nvp --bin runner-nvp --release

# 4. 打包为 NVP v5（NVOSPRG\x01，含 PT_TLS）并安装
python3 /workspace/NovaOS/tools/mknvp_elf.py \
  target/x86_64-unknown-hermit/release/runner-nvp \
  /workspace/NovaOS/build-nvp/WCRAFTV5.NVP wordcraft-v5 5
cp /workspace/NovaOS/build-nvp/WCRAFTV5.NVP /workspace/NovaOS/esp/NOVAOS/
```

在 NovaOS 终端执行 `run WCRAFTV5.NVP` 即可看到原版 WordCraft 的 ribbon、标尺、
文档页与状态栏，可直接用键盘输入，`Esc` 返回桌面。
