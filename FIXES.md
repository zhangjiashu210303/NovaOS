# pre 分支修复记录

对应审查报告：`NovaOS-实现问题报告.md`（commit `55b053a`）。
本分支（`pre`）只放源码，不含 `BOOTX64.EFI`、`*.EXE`、`*.DLL`、`*.img`。

> **验证范围**：当前环境是 Linux，没有 MSVC，无法产出 `BOOTX64.EFI`，也无法启动 QEMU 验证。下文每一项都做了能做的静态验证（见 §4），但**运行时行为仍需在 Windows + QEMU 上复测**。

---

## 1. 已修复

| 编号 | 问题 | 改动 | 做法 |
| --- | --- | --- | --- |
| P0-1 | `build.bat` 缺 `exfat.cpp`/`usb.cpp`/`wifi_crypto.cpp`，链接报 `LNK2019` | `build.bat`、`tools/check_sources.py`（新增） | 源列表与链接行补齐三个文件；新增校验脚本，检查两个构建脚本的源清单一致、链接行覆盖编译列表 |
| P0-2 | 任何程序出错即整机停机 | `kernel/pe.h`、`kernel/pe.cpp`、`kernel/idt.cpp` | PE 运行期间置 `g_peRunning`；异常处理器先调 `PeHandleFault()`，记录 `vector/rip/cr2`，`longjmp` 回 `PeRunFile` 的恢复点，打印 `crashed (...) ; terminated` 后回到 shell。工作线程上的 fault 会把该任务标记为 dead，避免反复重入同一条指令 |
| P0-3 | `RaiseException` 空实现，panic/throw 后继续跑 | `kernel/win32_proc.inc` | 改为走 `g_exitFn(code)` 结束程序；无钩子时进入 `thread_yield()` 死亡循环，不再"正常返回" |
| P0-4 | WiFi 扫描硬编码 5 个假 AP、连接只置 bool | `kernel/wifi.cpp`、`kernel/shell.cpp` | 删除假 AP 列表；`WifiScan()` 返回 0 并在串口说明"无适配器 / 无扫描驱动"；`WifiConnect()` 因无扫描结果而失败；面板显示 `No wireless adapter installed` / `scan driver not implemented` |
| P0-4 | 电池固定 70% | `kernel/shell.cpp` | 无 ACPI EC 时不画电量，改为空电池 + 一道横线 |
| P0-4 | `CreateWindowEx` / `VirtualProtect` 假成功且无人知晓 | `kernel/win32_lib.inc`、`kernel/win32_mem.inc` | 首次调用时各打印一次明确警告（行为保持兼容，避免直接把现有程序打崩） |
| P0-5 | `kfree` 是空函数，堆只增不减 | `kernel/heap.cpp`、`kernel/heap.h` | 重写为 first-fit + 地址有序双向链表 + 相邻块合并；块头 64 字节、记录 `span/lead/size`；支持 256/4096 对齐；拒绝 double free 与堆外指针；`operator delete` 真正回收 |
| P0-7 | `MAX_TASKS = 12`，槽位只增不减 | `kernel/tasking.cpp` | 提到 64，缓解长会话耗尽 |
| P1-3 | 堆地址不校验，落在 8 GiB 之外会 `#PF` | `kernel/main.cpp` | 改用 `AllocateMaxAddress`（上限 4 GiB-1），并对 `heapPhys + 192 MiB` 与 `PagingPhysLimit()` 做校验，不满足直接报错停机（而不是先崩在堆里） |
| P1-5 | 日期算出"1 月 32 日"，小时溢出不带进位 | `kernel/main.cpp` | 用 `days_from_civil` / `civil_from_days`（Howard Hinnant 算法）把启动时间转成 Unix 秒、加 uptime、再分解；跨月、闰年、跨年、负偏移都正确 |
| P1-19 | 空闲时每秒强制全屏重绘 | `kernel/shell.cpp` | 去掉 `now - g_lastDraw >= 100`，改为托盘时钟分钟变化（`TimerTicks()/6000`）才重绘；输入/动画/dirty 仍即时重绘 |
| P2-8 / §4 | README 多处与代码不符 | `README.md`、`kernel/sysmem.h`、`kernel/win32_mem.inc` | 64 MiB → 192 MiB；`multitasking` → 协作式；`MODES.TXT` 说明实际不写；`USB boot` 说明是 UEFI 文件服务预读；exFAT 说明已可读（MBR、仅根目录）；Python 说明当前不可运行 |
| P2-4 | 无自动测试 | `tools/tests/`（新增） | 主机侧单元测试：堆分配器（复用/合并/对齐/野指针/5000 次随机 churn/数据完整性）与日期算法；`tools/tests/run.sh` 一键运行 |

## 2. 行为变化（需要在 QEMU 里重点复测）

1. **程序崩溃不再停机**：`run` 一个会空指针/除零的程序，预期终端出现
   `run: 'X.EXE' crashed (page fault rip=... cr2=...); terminated`，随后 shell 仍可输入。
2. **Rust `panic!` / C++ `throw` 会直接结束程序**，退出码为异常码；不会再"继续执行然后随机崩"。
3. **`wifi scan` 返回 0 个网络**，`wifi connect` 报 `no scan results`；设置面板显示"无适配器/无扫描驱动"。这是有意为之，不再是演示数据。
4. **内存可回收**：反复 `ls`、`run` 小程序、开关窗口，`HeapUsed` 应回落而不是单调上涨。`run` 的 PE 映像本身仍未释放（见 §3）。
5. **日期正确**：把 RTC 设到 1 月 31 日 23:30，等一小时应显示 2 月 1 日 00:30。
6. **空闲不再每秒重绘**：桌面静止时 CPU 占用应明显下降；托盘时间每分钟更新一次。

## 3. 未修（及原因）

| 编号 | 项 | 原因 |
| --- | --- | --- |
| P0-2 剩余 | 内核自身 fault 仍 `cpu_halt` | 没有内核态恢复点；在没有可启动环境的情况下做"内核 panic 恢复"风险过高 |
| P0-5 剩余 | PE/DLL 映像退出不释放 | 程序返回后窗口回调仍指向映像代码；必须先让 `Wm` 支持按程序关闭窗口，否则释放即崩 |
| P0-6 | 无持久化 | 需要 FS 写接口 + RAM 盘到磁盘镜像的同步，属于新子系统 |
| P0-7 剩余 | 仍是协作式调度 | 抢占要把 `isr_common` 的中断帧与 `context_switch` 的 callee-saved 帧统一，属于调度器重构，必须边跑边调 |
| P0-8 | 无 AHCI / xHCI HID / HDA / DHCP | 四个独立驱动模块，无法在本环境验证 |
| P1-2/P1-4 | 固定 8 GiB 恒等映射、无 NX/W^X | PE 映像在堆上执行，启用 NX 前必须先有"代码页"映射；否则所有程序立刻 `#PF` |
| P1-6…P1-18 | NTFS 子目录/属性、CJK 字形、TLS、网络状态机、子模块 | 单项工作量都大于本轮全部改动；其中 `.gitmodules` 需要确认 fork 的上游 URL，贸然添加会让 `submodule update` 失败得更早 |
| P2-1 | 无 LICENSE | 授权方式需仓库作者决定，不能代为选择 |

## 4. 本轮验证

| 手段 | 结果 |
| --- | --- |
| `clang++ --target=x86_64-pc-windows-msvc -fms-extensions -std=c++20 -fsyntax-only` 跑全部 41 个 `kernel/*.cpp` | 0 错误 |
| 堆分配器单元测试（Linux + ASan，`tools/tests/run.sh`） | 通过：复用、相邻合并、4096 对齐、double free/野指针被忽略、2000 次分配释放循环不耗尽、5000 次随机 churn 数据完整、`HeapUsed` 归零 |
| 日期算法单元测试（`tools/tests/run.sh`） | 通过：`1/31 + 1h`、闰年 `2/28 + 2h`、跨年、负偏移 |
| `python3 tools/check_sources.py` | `ok: build scripts agree`（40 个 cpp；`log.cpp` 为未被任何脚本编译的孤儿文件，仅告警） |
| MSVC 实际编译 + `run-test.bat` 启动 | **未做**（本机无 Windows 工具链） |

建议的复测顺序：

```bat
build.bat
python tools\check_sources.py
run-test.bat
```

进入桌面后：`wifi scan`（应为 0）、`run HELLO.EXE`、再 `run` 一个故意除零的程序（应回到 shell）、反复 `ls` 观察 `sysinfo` 的堆占用。

## 5. 已知取舍

- `VirtualProtect` 仍返回成功，只是加了警告。改成失败会让大量 CRT 初始化路径直接拒绝启动，在没有运行验证的情况下不适合。
- `CreateWindowEx` 仍返回假句柄，只是加了警告。真正的修法是把它接到 `WmAppCreate`，但那需要把 Win32 消息泵映射到 NovaOS 的 `WM_APP` 回调，属于新子系统。
- 堆从 bump 改成 free list 后，**任何潜在的 use-after-free 都会从"静默"变成"可见"**。这是修 P0-5 必须承担的风险，也是复测时要重点观察的地方。

## 6. 真正的 IA-32e ring1 / ring2（本轮新增）

不再是 UI 标签或伪实现：内核现在用 `IRETQ` 真正进入 CPL1/CPL2 执行 payload，并通过 `INT 0x80`（DPL=3 的 64-bit interrupt gate）返回 ring0。新增 shell 命令 `ring`，四项实测全部 PASS。

### 6.1 新增/改动文件

| 文件 | 作用 |
| --- | --- |
| `kernel/ring.h` / `kernel/ring.cpp` | probe driver：`RingProbe` / `RingSyscall` / `RingHandleFault`；用 `pe_setjmp`/`pe_longjmp` 把外层环的 syscall 返回与故障安全unwrap回 ring0 |
| `kernel/lowlevel.asm` | `ring_enter`（IRETQ 帧）、`ring_current_cpl`、benign 与 `cli` fault payload |
| `kernel/isr.asm` | `isr128`（INT 0x80 入口桩） |
| `kernel/gdt.h` / `kernel/gdt.cpp` | 新增 DPL=1/2 的 64-bit code/data 段选择子；`Tss` 改为 packed 架构布局 |
| `kernel/idt.h` / `kernel/idt.cpp` | 安装 DPL=3 的 0x80 gate；`set_gate` 支持 dpl/ist；`IdtSetSyscallStack`（可选 IST1） |
| `kernel/tasking.cpp` | `interrupt_dispatch` 分发 0x80 到 `RingSyscall` |
| `kernel/shell.cpp` | `ring` 命令与 help 条目 |
| `build.bat` / `tools/build.sh` / `tools/cross_build.sh` | 编译清单加入 `ring.cpp`/`ring.obj` |

### 6.2 关键 bug：`Tss` 布局错位（已修复）

`struct Tss` 原先 `u32 reserved0` 后跟 `u64 rsp0`，自然对齐会在偏移 0x04 插入 4 字节 padding，使 `rsp0` 落在偏移 0x08、`ist[0]` 落在 0x28。但 IA-32e 硬件按**架构偏移**读 `RSP0`=0x04、`IST1`=0x24。结果是：

- CPU 从 0x04 读到的 8 字节 = `[4B padding=0 | rsp0 低32位]`，拼成非 canonical 地址 `0x71714738_00000000`；
- payload 执行 `INT 0x80` 从 CPL1→CPL0 时用这个非法栈切换 → `#GP(0)`（error code=0）→ 再切回时仍失败 → `#DF` → triple fault；
- 现象：只打印 `RING: probe r1 ...` 就死机，handler 从未进入。

修复：`#pragma pack(push,1)` 包裹 `Tss`，使每个字段严格落在架构偏移；同时把 TSS 描述符 access 从 `0xE9`（DPL=3）改为 `0x89`（DPL=0）。packed 修正后 `RSP0` 被正确读为 `r0top`，栈切换成功，`INT 0x80` 正常进入 handler。

### 6.3 QEMU/OVMF 实测结果

```
CPL1 benign  : entered=yes observed=CPL1 syscall=CPL1  PASS
CPL1 CLI test : fault vector=13 at CPL1  PASS (#GP, CPL>0 cannot cli)
CPL2 benign  : entered=yes observed=CPL2 syscall=CPL2  PASS
CPL2 CLI test : fault vector=13 at CPL2  PASS (#GP, CPL>0 cannot cli)
```

- 四项全部 PASS，无 triple fault，probe 后 shell 继续存活。
- benign probe 证明 `IRETQ→CPL1/2` 与 `INT 0x80→R0` 的双向切换是硬件真实完成的（`CS&3` 与内核回显一致）。
- `cli` fault probe 证明这是**真实硬件特权级**：CPL0-only 指令在 CPL1/2 触发 `#GP(13)`，由 `RingHandleFault` 捕获并 longjmp 回 ring0，不冲击内核。

### 6.4 验证命令

```bash
bash tools/cross_build.sh                 # 交叉编译
cp build-cross/BOOTX64.EFI /tmp/nova-esp/EFI/BOOT/BOOTX64.EFI
# QEMU/OVMF 启动，shell 中输入：ring
```
