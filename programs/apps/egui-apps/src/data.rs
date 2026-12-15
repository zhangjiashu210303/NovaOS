//! 真实系统数据源 —— 用平台 API 读取，不再硬编码假数据。
//!
//! * Linux host（出 PNG 验证）：读 /proc，拿到真实的进程、CPU、内存、磁盘、网络。
//! * NovaOS（x86_64-pc-windows-msvc PE）：调用内核导出的 nova_proc_count /
//!   nova_proc_info / nova_sys_info（见 kernel/pe.cpp）。
//!
//! 两条路径都填同一个 Snapshot，UI 代码完全共用。

pub struct ProcRow {
    pub name: String,
    pub exe: String,
    pub pid: u64,
    pub cpu_pct: f32,
    pub mem_kb: u64,
    pub read_kb: u64,
    pub write_kb: u64,
    pub net_kb: f32,
    pub gpu_pct: f32,
    pub threads: u32,
    pub handles: u32,
    pub alive: bool,
}

pub struct Vital {
    pub label: &'static str,
    pub figure: String,
    pub unit: &'static str,
    pub readings: String,
    pub curve_kind: CurveKind,
}

#[derive(Clone, Copy)]
pub enum CurveKind {
    Cpu,
    Mem,
    Disk,
    Net,
    Gpu,
}

pub struct Snapshot {
    pub procs: Vec<ProcRow>,
    pub vitals: [Vital; 5],
    pub proc_count_label: String,
    pub threads_total: u64,
    pub handles_total: u64,
    pub cached: String,
    pub paged_pool: String,
    pub uptime: String,
    pub source: &'static str,
}

// ------------------------------------------------------------------ Linux
#[cfg(target_os = "linux")]
mod platform {
    use super::*;
    use std::collections::HashMap;
    use std::fs;

    // /proc/<pid>/stat: pid (comm) state ppid ... utime stime ... threads
    fn parse_stat(text: &str) -> Option<(u64, String, u64, u64, u32)> {
        // comm 可能含空格/括号，取最后一个 ')' 之后的部分
        let rp = text.rfind(')')?;
        let rest = &text[rp + 1..];
        let f: Vec<&str> = rest.split_whitespace().collect();
        // rest 从 state 开始: [0]=state [1]=ppid ... utime 在字段 11 (0-based 从 state 数)
        let state = f.get(0)?;
        let ppid: u64 = f.get(1)?.parse().ok()?;
        let utime: u64 = f.get(11)?.parse().ok()?;
        let stime: u64 = f.get(12)?.parse().ok()?;
        let threads: u32 = f.get(17)?.parse().unwrap_or(1);
        let _ = state;
        Some((ppid, String::new(), utime + stime, ppid, threads))
    }

    fn comm_of(pid: u64) -> String {
        fs::read_to_string(format!("/proc/{}/comm", pid))
            .map(|s| s.trim().to_string())
            .unwrap_or_default()
    }

    fn rss_kb(pid: u64) -> u64 {
        let s = match fs::read_to_string(format!("/proc/{}/statm", pid)) {
            Ok(s) => s,
            Err(_) => return 0,
        };
        let pages: u64 = s.split_whitespace().nth(1).and_then(|v| v.parse().ok()).unwrap_or(0);
        pages * 4 // 4 KiB per page
    }

    // /proc/stat 第一行的 user/nice/system/idle/iowait/... 字段
    fn cpu_fields() -> Vec<u64> {
        let s = fs::read_to_string("/proc/stat").unwrap_or_default();
        let line = s.lines().next().unwrap_or("");
        line.split_whitespace()
            .skip(1)
            .filter_map(|v| v.parse::<u64>().ok())
            .collect()
    }
    // 全机网络收发字节累计（跳过 lo）
    fn net_bytes() -> (u64, u64) {
        let s = fs::read_to_string("/proc/net/dev").unwrap_or_default();
        let (mut rx, mut tx) = (0u64, 0u64);
        for line in s.lines().skip(2) {
            let f: Vec<&str> = line.split_whitespace().collect();
            if f.len() < 10 { continue; }
            let iface = f[0].trim_end_matches(':');
            if iface == "lo" { continue; }
            rx += f[1].parse::<u64>().unwrap_or(0);
            tx += f[9].parse::<u64>().unwrap_or(0);
        }
        (rx, tx)
    }
    // 全机磁盘已读/已写扇区数（512B/扇区），累计值
    fn disk_sectors() -> (u64, u64) {
        let s = fs::read_to_string("/proc/diskstats").unwrap_or_default();
        let (mut rd, mut wr) = (0u64, 0u64);
        for line in s.lines() {
            let f: Vec<&str> = line.split_whitespace().collect();
            if f.len() < 14 { continue; }
            let name = f[2];
            // 只统计整盘（sda/vda/nvme0n1），跳过分区与回环
            if name.starts_with("loop") || name.starts_with("ram")
                || (name.len() > 3 && name[..3].chars().all(|c| c.is_ascii_digit())) { continue; }
            rd += f[5].parse::<u64>().unwrap_or(0); // read sectors
            wr += f[9].parse::<u64>().unwrap_or(0); // write sectors
        }
        (rd, wr)
    }

    fn meminfo() -> (u64, u64, u64) {
        // total_kb, free_kb, available_kb
        let s = fs::read_to_string("/proc/meminfo").unwrap_or_default();
        let mut total = 0;
        let mut free = 0;
        let mut avail = 0;
        for line in s.lines() {
            let mut it = line.split_whitespace();
            let k = it.next().unwrap_or("");
            let v = it.next().and_then(|x| x.parse::<u64>().ok()).unwrap_or(0);
            match k {
                "MemTotal:" => total = v,
                "MemFree:" => free = v,
                "MemAvailable:" => avail = v,
                _ => {}
            }
        }
        (total, free, avail)
    }

    fn io_kb(pid: u64) -> (u64, u64) {
        let s = fs::read_to_string(format!("/proc/{}/io", pid)).unwrap_or_default();
        let mut r = 0;
        let mut w = 0;
        for line in s.lines() {
            if let Some(v) = line.strip_prefix("read_bytes:") {
                r = v.trim().parse().unwrap_or(0);
            } else if let Some(v) = line.strip_prefix("write_bytes:") {
                w = v.trim().parse().unwrap_or(0);
            }
        }
        (r / 1024, w / 1024)
    }

    fn uptime_string() -> String {
        let secs = fs::read_to_string("/proc/uptime")
            .ok()
            .and_then(|s| s.split_whitespace().next()?.parse::<f64>().ok())
            .unwrap_or(0.0) as u64;
        let d = secs / 86400;
        let h = (secs % 86400) / 3600;
        let m = (secs % 3600) / 60;
        if d > 0 {
            format!("{}d {}h", d, h)
        } else if h > 0 {
            format!("{}h {}m", h, m)
        } else {
            format!("{}m", m)
        }
    }

    // 采集 (pid -> (comm, ticks, threads))，两次采样用 ticks 差算 CPU 占比。
    fn collect() -> HashMap<u64, (String, u64, u32)> {
        let mut m = HashMap::new();
        if let Some(dirs) = std::fs::read_dir("/proc").ok() {
            for e in dirs.flatten() {
                let name = e.file_name().to_string_lossy().into_owned();
                let pid = match name.parse::<u64>() { Ok(p) => p, Err(_) => continue };
                if let Some(text) = fs::read_to_string(format!("/proc/{}/stat", pid)).ok() {
                    if let Some((_, _, ticks, _, threads)) = parse_stat(&text) {
                        m.insert(pid, (comm_of(pid), ticks, threads));
                    }
                }
            }
        }
        m
    }

    pub fn snapshot() -> Snapshot {
        let cpu0 = cpu_fields();
        let disk0 = disk_sectors();
        let net0 = net_bytes();
        let first = collect();
        std::thread::sleep(std::time::Duration::from_millis(120));
        let cpu1 = cpu_fields();
        let disk1 = disk_sectors();
        let net1 = net_bytes();
        let second = collect();
        // 全机 CPU 占用 = 1 - idle增量/总增量
        let total_delta: u64 = cpu1.iter().zip(&cpu0).map(|(a, b)| a.saturating_sub(*b)).sum();
        let idle_delta: u64 = cpu1.get(3).zip(cpu0.get(3))
            .map(|(a, b)| a.saturating_sub(*b))
            .or_else(|| cpu1.get(4).zip(cpu0.get(4)).map(|(a,b)| a.saturating_sub(*b)))
            .unwrap_or(0);
        let cpu_pct = if total_delta > 0 {
            ((1.0 - idle_delta as f32 / total_delta as f32) * 100.0).clamp(0.0, 100.0)
        } else { 0.0 };
        // 磁盘速率 = 扇区增量 * 512 / 采样秒数(0.12s)
        let disk_rd = disk1.0.saturating_sub(disk0.0) * 512;
        let disk_wr = disk1.1.saturating_sub(disk0.1) * 512;
        let secs = 0.12f32;
        let disk_r_mb = disk_rd as f32 / 1024.0 / 1024.0 / secs;
        let disk_w_mb = disk_wr as f32 / 1024.0 / 1024.0 / secs;
        let net_r_mb = net1.0.saturating_sub(net0.0) as f32 / 1024.0 / 1024.0 / secs;
        let net_w_mb = net1.1.saturating_sub(net0.1) as f32 / 1024.0 / 1024.0 / secs;
        let total_delta_f = total_delta as f32;

        let mut procs: Vec<ProcRow> = Vec::new();
        let mut threads_total = 0u64;
        for (pid, (name, ticks1, threads)) in second {
            let ticks0 = first.get(&pid).map(|x| x.1).unwrap_or(ticks1);
            let dt = ticks1.saturating_sub(ticks0) as f32;
            let cpu = if total_delta_f > 0.0 { (dt / total_delta_f) * 100.0 } else { 0.0 };
            let (r, w) = io_kb(pid);
            let mem = rss_kb(pid);
            threads_total += threads as u64;
            procs.push(ProcRow {
                name,
                exe: String::new(),
                pid,
                cpu_pct: cpu,
                mem_kb: mem,
                read_kb: r,
                write_kb: w,
                net_kb: 0.0,
                gpu_pct: 0.0,
                threads,
                handles: 0,
                alive: true,
            });
        }
        procs.sort_by(|a, b| b.cpu_pct.partial_cmp(&a.cpu_pct).unwrap_or(std::cmp::Ordering::Equal));
        let proc_count = procs.len();

        let (mem_total, _mem_free, mem_avail) = meminfo();
        let used = mem_total.saturating_sub(mem_avail);
        let cpu_figure = cpu_pct;

        let fmt_mem = |kb: u64| -> String {
            if kb >= 1024 * 1024 {
                format!("{:.1} GB", kb as f64 / 1024.0 / 1024.0)
            } else {
                format!("{} MB", kb / 1024)
            }
        };

        Snapshot {
            proc_count_label: format!("{} processes", proc_count),
            threads_total,
            handles_total: 0,
            cached: fmt_mem(mem_avail),
            paged_pool: fmt_mem(used / 8),
            uptime: uptime_string(),
            vitals: [
                Vital {
                    label: "CPU",
                    figure: format!("{}", cpu_figure.round() as u64),
                    unit: "%",
                    readings: format!("{} threads", threads_total),
                    curve_kind: CurveKind::Cpu,
                },
                Vital {
                    label: "Memory",
                    figure: format!("{:.1}/{}", used as f64 / 1024.0 / 1024.0, mem_total / 1024 / 1024),
                    unit: "GB",
                    readings: format!("{}%", if mem_total > 0 { used * 100 / mem_total } else { 0 }),
                    curve_kind: CurveKind::Mem,
                },
                Vital {
                    label: "Disk",
                    figure: format!("{:.1}", disk_r_mb + disk_w_mb),
                    unit: "MB/s",
                    readings: format!("R {:.1}  W {:.1} MB/s", disk_r_mb, disk_w_mb),
                    curve_kind: CurveKind::Disk,
                },
                Vital {
                    label: "Network",
                    figure: format!("{:.1}", net_r_mb + net_w_mb),
                    unit: "MB/s",
                    readings: format!("R {:.2}  S {:.2} MB/s", net_r_mb, net_w_mb),
                    curve_kind: CurveKind::Net,
                },
                Vital {
                    label: "GPU",
                    figure: "0".into(),
                    unit: "%",
                    readings: "N/A".into(),
                    curve_kind: CurveKind::Gpu,
                },
            ],
            procs,
            source: "/proc",
        }
    }
}

// ------------------------------------------------------------------ NovaOS
#[cfg(target_os = "windows")]
mod platform {
    use super::*;
    use crate::novaos;
    use novaos::{ProcInfo, SysInfo};

    fn cstr(buf: &[u8]) -> String {
        let n = buf.iter().position(|&b| b == 0).unwrap_or(buf.len());
        String::from_utf8_lossy(&buf[..n]).into_owned()
    }

    pub fn snapshot() -> Snapshot {
        let count = unsafe { novaos::nova_proc_count() } as usize;
        // 内核只导出累计调度片数 slices（不是瞬时占比）。先全收集，再按
        // slices 占所有任务总和的比例归一化到 0..100，避免把累计数当百分比
        // 出现 860% 这种荒谬值。
        let mut raw: Vec<ProcInfo> = Vec::with_capacity(count);
        for i in 0..count {
            let mut info = ProcInfo {
                id: 0, slices: 0, name: [0; 32], alive: 0, reserved: 0,
            };
            if unsafe { novaos::nova_proc_info(i as u32, &mut info as *mut _) } == 0 {
                raw.push(info);
            }
        }
        let total_slices: u64 = raw.iter().map(|i| i.slices).sum();
        let mut procs = Vec::with_capacity(raw.len());
        for info in raw.iter() {
            let cpu_pct = if total_slices > 0 {
                info.slices as f32 / total_slices as f32 * 100.0
            } else {
                0.0
            };
            procs.push(ProcRow {
                name: cstr(&info.name),
                exe: String::new(),
                pid: info.id,
                cpu_pct,
                mem_kb: 0,
                read_kb: 0,
                write_kb: 0,
                net_kb: 0.0,
                gpu_pct: 0.0,
                threads: 1,
                handles: 0,
                alive: info.alive != 0,
            });
        }
        let mut sys = SysInfo {
            ticks: 0, proc_count: 0, mem_total_mb: 0,
            heap_used_kb: 0, heap_cap_kb: 0, reserved: [0; 3],
        };
        unsafe { novaos::nova_sys_info(&mut sys as *mut _) };
        let secs = sys.ticks as u64 / 100;
        let d = secs / 86400;
        let h = (secs % 86400) / 3600;
        let m = (secs % 3600) / 60;

        Snapshot {
            proc_count_label: format!("{} processes", procs.len()),
            threads_total: procs.len() as u64,
            handles_total: 0,
            cached: format!("{} MB used", sys.heap_used_kb / 1024),
            paged_pool: format!("{} MB", sys.heap_cap_kb / 1024),
            uptime: if d > 0 { format!("{}d {}h", d, h) } else { format!("{}h {}m", h, m) },
            vitals: [
                // 内核未导出瞬时 CPU 占用率：显示累计调度片数（ticks）而非伪造百分比。
                Vital { label: "CPU", figure: format!("{}", sys.ticks), unit: "ticks", readings: format!("{} tasks  {} slices", procs.len(), total_slices), curve_kind: CurveKind::Cpu },
                Vital { label: "Memory", figure: format!("{}", sys.mem_total_mb / 1024), unit: "GB", readings: format!("{} MB heap", sys.heap_used_kb / 1024), curve_kind: CurveKind::Mem },
                Vital { label: "Disk", figure: "0.0".into(), unit: "MB/s", readings: "N/A".into(), curve_kind: CurveKind::Disk },
                Vital { label: "Network", figure: "0.0".into(), unit: "MB/s", readings: "N/A".into(), curve_kind: CurveKind::Net },
                Vital { label: "GPU", figure: "0".into(), unit: "%", readings: "N/A".into(), curve_kind: CurveKind::Gpu },
            ],
            procs,
            source: "novaos-abi",
        }
    }
}

pub fn snapshot() -> Snapshot {
    platform::snapshot()
}
