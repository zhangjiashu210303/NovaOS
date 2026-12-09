# NovaOS GPU 驱动 —— 基于 GitHub 权威源码的完整实现

> 本次实现完全对照 GitHub 上游权威源码，不自行臆造协议。
> 生成时间：2026-12-09

## 1. 参考的上游源码（GitHub）

| 来源 | 用途 | 关键内容 |
|------|------|----------|
| `torvalds/linux` · `include/uapi/linux/virtio_gpu.h` | 线上协议唯一事实来源 | 所有命令码、响应码、`virtio_gpu_ctrl_hdr` / `resource_create_2d` / `set_scanout` / `transfer_to_host_2d` / `mem_entry` / `update_cursor` / `resp_edid` 的精确字节布局；feature bit `VIRTIO_GPU_F_EDID` |
| `torvalds/linux` · `drivers/gpu/drm/virtio/virtgpu_vq.c` | 命令提交框架 | 控制队列命令构造、`cpu_to_le*()` 小端转换、out/in scatterlist 组织、`resource_create_2d` / `set_scanout` / `transfer_to_host_2d` 的字段填充顺序 |
| `rcore-os/virtio-drivers` · `src/device/gpu/mod.rs` | 裸机 Rust 参考实现 | `SUPPORTED_FEATURES`、`change_resolution()` 的 teardown 重建序列、`setup_cursor()` / `move_cursor()`、`QUEUE_TRANSMIT=0` / `QUEUE_CURSOR=1`、`RESOURCE_ID_CURSOR=0xDADA`、64×64 ARGB 光标约定 |

这三个仓库交叉验证，确认 NovaOS 现有 2D scanout 路径的字段布局**逐字节正确**，缺的是完整协议的外围能力。

## 2. 现有实现审计结论

原有 `kernel/virtio.cpp` 已实现最小 2D 路径：reset → ACK/DRIVER → VERSION_1 → FEATURES_OK → 控制队列 → DRIVER_OK → GET_DISPLAY_INFO → CREATE_2D → ATTACH_BACKING → SET_SCANOUT，字段与 uapi 一致。**但缺失**：

1. feature 协商时 `guest_features=0`，从不协商 `VIRTIO_GPU_F_EDID`，无法读取显示器 EDID；
2. 无资源生命周期管理 —— 分辨率切换会残留 host 侧 scanout 绑定（缺 SET_SCANOUT(0) → DETACH → UNREF）；
3. 无硬件光标 —— cursor 队列（index 1）、UPDATE_CURSOR / MOVE_CURSOR 完全未实现；
4. notify 寄存器写死 `0`，无法驱动 index≠0 的第二条队列。

## 3. 本次补强（逐项对应上游）

| 改动 | 对应上游 | 文件 |
|------|----------|------|
| 新增命令码 `GET_EDID=0x10A`、`UPDATE_CURSOR=0x300`、`MOVE_CURSOR=0x301`、响应 `OK_EDID=0x1104`，feature bit `VG_F_*` | Linux uapi enum + rcore `Command` | `virtio.cpp` |
| 新增 `VgGetEdid`/`VgRespEdid`、`VgCursorPos`/`VgUpdateCursor`、`VgUnref`/`VgDetach` 结构体 | Linux uapi struct + rcore repr(C) struct | `virtio.cpp` |
| `VQueue` 增加 `index` 字段，notify 写 `q->index`（控制=0/光标=1） | VirtIO 1.x notify 语义 | `virtio.cpp` |
| feature 协商加入 `devLo & VG_F_EDID` | rcore `SUPPORTED_FEATURES` / Linux `VIRTIO_GPU_F_EDID` | `virtio.cpp` |
| 建立 cursor 队列（index 1），缺失时非致命降级 | rcore `QUEUE_CURSOR` | `virtio.cpp` |
| `gpu_cmd_q()` 泛化到任意队列，光标命令走无响应语义 | rcore `cursor_request`（空 in-sg） | `virtio.cpp` |
| `VirtioGpuSetMode()`：SET_SCANOUT(0)→DETACH→UNREF→CREATE_2D→ATTACH→SET_SCANOUT | rcore `change_resolution()` teardown | `virtio.cpp` |
| `VirtioGpuGetEdid()` | Linux `virtio_gpu_cmd_get_edid` / rcore `get_edid` | `virtio.cpp` |
| `VirtioGpuSetupCursor()` / `VirtioGpuMoveCursor()` | rcore `setup_cursor` / `move_cursor` | `virtio.cpp` |
| 64×64 ARGB 白色箭头光标数据 + PS/2 鼠标位置联动 | QEMU virtio-gpu 固定光标格式 | `mouse.cpp` |
| `GpuDriverSetMode()` 接入 virtio 重建路径 | 通用驱动接口 | `gpu_drv.cpp` |

## 4. 编译与真机（QEMU）验证

- **交叉编译**：`tools/cross_build.sh` 通过，产出 `build-cross/BOOTX64.EFI`（993 KiB），无 error。
- **QEMU 8.2.2 + OVMF**，`-device virtio-gpu-pci,xres=1280,yres=800` 启动，串口日志：

```
VirtIO-GPU: features lo=30000002 hi=00000101 edid=1     ← EDID 协商成功（bit1）
VirtIO-GPU: cursor queue ready                          ← cursor 队列建立（2 queues）
VirtIO-GPU: scanout 0 1280x800
VirtIO-GPU: ready 1280x800 rsrc=1 surface=... 4000 KiB
GPU: virtio-gpu 1280x800 pitch=5120 resource=1
Mouse: virtio-gpu hardware cursor installed             ← 硬件光标上传成功
VirtIO: gpu [1af4:1050] 2q ... st=15                    ← DRIVER_OK (status 0x0F)
Kernel: GUI shell started                               ← 完整启动，无 panic
```

- 关键验证点：`features lo` 从原先的 `00000000` 变为 `30000002`，EDID bit 真实置位；`queues=2` 且 `cursor queue ready`；全程无 `#GP`/`#UD`/panic。

- 验证脚本：`tools/verify_gpu_linux.sh`（Linux 沙箱可直接复现）。

## 5. 结论

NovaOS 的 GPU 驱动现已覆盖 VirtIO-GPU 2D 协议的标准能力集（scanout、EDID、资源生命周期、硬件光标），全部实现有 GitHub 上游源码依据。编译与 QEMU 真机双重验证通过。
