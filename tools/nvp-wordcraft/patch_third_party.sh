#!/usr/bin/env bash
# Patch third-party crates for the bare-metal NVP (x86_64-unknown-hermit) target.
#
# WHY: the original 438k-line WordCraft source is compiled UNCHANGED. These
# edits touch only cargo registry/git CACHE copies of third-party crates whose
# platform cfgs assume "not wasm32 => unix". On the NVP bare-metal target none
# of unix/windows/wasm32 hold, so their enums become empty or their unix-only
# code fails to link. Each patch makes the crate treat hermit like a headless
# platform. Idempotent: safe to re-run.
set -euo pipefail

REG=$(find "$HOME/.cargo/registry/src" -maxdepth 1 -type d -name 'index.crates.io-*' | head -1)
GC=$(find "$HOME/.cargo/git/checkouts" -maxdepth 1 -type d -name 'craft-libs-*' | head -1)

echo "registry: $REG"
echo "craft-libs cache: $GC"

# ---------------------------------------------------------------------------
# 1) craft-platform: Worker enum has no variant for a headless target.
#    Add an inert None variant + start_active fallback + Drop match arm.
# ---------------------------------------------------------------------------
F="$GC/21804e1/crates/platform/src/appearance.rs"
if [ -f "$F" ] && ! grep -q 'Worker::None' "$F"; then
  cp -f "$F" "$F.nvp-bak"
  python3 - "$F" <<'PY'
import sys
p=sys.argv[1]; s=open(p).read()
s=s.replace('''    #[cfg(any(windows, target_os = "macos"))]
    Native { stop: std::sync::mpsc::Sender<()>, finished: std::sync::mpsc::Receiver<()>, thread: Option<std::thread::JoinHandle<()>> },
}''','''    #[cfg(any(windows, target_os = "macos"))]
    Native { stop: std::sync::mpsc::Sender<()>, finished: std::sync::mpsc::Receiver<()>, thread: Option<std::thread::JoinHandle<()>> },
    #[cfg(not(any(unix, windows, target_os = "macos")))]
    None,
}''')
s=s.replace('''        #[cfg(not(any(all(unix, not(target_os = "macos"), not(target_arch = "wasm32")), windows, target_os = "macos")))]
        {
            let _ = (active, wake);
            None
        }''','''        #[cfg(not(any(all(unix, not(target_os = "macos"), not(target_arch = "wasm32")), windows, target_os = "macos")))]
        {
            let shared = Arc::new(Shared::new(active, Box::new(wake)));
            Some(Self { shared, worker: Worker::None })
        }''')
s=s.replace('''                #[cfg(any(windows, target_os = "macos"))]
                Worker::Native { stop, finished, thread } => {''','''                #[cfg(not(any(unix, windows, target_os = "macos")))]
                Worker::None => {}
                #[cfg(any(windows, target_os = "macos"))]
                Worker::Native { stop, finished, thread } => {''')
open(p,'w').write(s)
print("  craft-platform: Worker::None added")
PY
fi

# ---------------------------------------------------------------------------
# 2) filetime: unix backend uses libc MetadataExt. Add a pure-std nvp backend.
# ---------------------------------------------------------------------------
FT="$REG/filetime-0.2.29"
if [ -d "$FT" ] && [ ! -f "$FT/src/nvp.rs" ]; then
  cat > "$FT/src/nvp.rs" <<'EOF'
//! NVP bare-metal filetime backend: pure std, no libc / MetadataExt.
use crate::FileTime;
use std::fs;
use std::io;
use std::path::Path;
use std::time::{SystemTime, UNIX_EPOCH};
fn ft_from(st: io::Result<SystemTime>) -> FileTime {
    match st {
        Ok(t) => match t.duration_since(UNIX_EPOCH) {
            Ok(d) => FileTime::from_unix_time(d.as_secs() as i64, d.subsec_nanos()),
            Err(_) => FileTime::zero(),
        },
        Err(_) => FileTime::zero(),
    }
}
pub fn from_last_modification_time(m: &fs::Metadata) -> FileTime { ft_from(m.modified()) }
pub fn from_last_access_time(m: &fs::Metadata) -> FileTime { ft_from(m.accessed()) }
pub fn from_creation_time(m: &fs::Metadata) -> Option<FileTime> { m.created().ok().map(|t| ft_from(Ok(t))) }
pub fn open(p: &Path) -> io::Result<fs::File> { fs::File::open(p) }
pub fn set_symlink_file_times(_p: &Path, _a: FileTime, _m: FileTime) -> io::Result<()> { Ok(()) }
EOF
  python3 - "$FT/src/lib.rs" <<'PY'
import sys
p=sys.argv[1]; s=open(p).read()
old='''    } else if #[cfg(all(target_family = "wasm", not(target_os = "emscripten")))] {
        #[path = "wasm.rs"]
        mod imp;
    } else {'''
new='''    } else if #[cfg(all(target_family = "wasm", not(target_os = "emscripten")))] {
        #[path = "wasm.rs"]
        mod imp;
    } else if #[cfg(target_os = "hermit")] {
        #[path = "nvp.rs"]
        mod imp;
    } else {'''
assert old in s
open(p,'w').write(s.replace(old,new))
print("  filetime: nvp backend added")
PY
fi

# ---------------------------------------------------------------------------
# 3) tar: headless/wasm-style path helpers for hermit.
# ---------------------------------------------------------------------------
TAR="$REG/tar-0.4.46"
if [ -d "$TAR" ]; then
  python3 - "$TAR/src" <<'PY'
import sys,os
root=sys.argv[1]
for dp,_,fns in os.walk(root):
  for fn in fns:
    if not fn.endswith('.rs'): continue
    p=os.path.join(dp,fn); s=open(p).read(); o=s
    s=s.replace('all(unix, not(target_arch = "wasm32"))','all(unix, not(target_arch = "wasm32"), not(target_os = "hermit"))')
    s=s.replace('any(unix, windows), not(target_arch = "wasm32")','any(unix, windows), not(target_arch = "wasm32"), not(target_os = "hermit")')
    s=s.replace('cfg(target_arch = "wasm32")','cfg(any(target_arch = "wasm32", target_os = "hermit"))')
    s=s.replace('any(windows, target_arch = "wasm32")','any(windows, target_arch = "wasm32", target_os = "hermit")')
    s=s.replace('any(windows, not(feature = "xattr"), target_arch = "wasm32")','any(windows, not(feature = "xattr"), target_arch = "wasm32", target_os = "hermit")')
    s=s.replace('any(target_arch = "wasm32", target_os = "hermit", target_os = "hermit")','any(target_arch = "wasm32", target_os = "hermit")')
    if s!=o: open(p,'w').write(s)
print("  tar: hermit cfgs added")
PY
fi

echo "third-party patching done."

# ---------------------------------------------------------------------------
# 4) rfd: native file dialogs. Add an inert hermit backend (all dialogs cancel).
# ---------------------------------------------------------------------------
RFD="$REG/rfd-0.17.2"
if [ -d "$RFD" ] && [ ! -f "$RFD/src/backend/nvp.rs" ]; then
  cat > "$RFD/src/backend/nvp.rs" <<'EOF'
//! NVP bare-metal rfd backend: every dialog resolves as cancelled.
use crate::backend::{
    AsyncFilePickerDialogImpl, AsyncFileSaveDialogImpl, AsyncFolderPickerDialogImpl,
    AsyncMessageDialogImpl, DialogFutureType, FilePickerDialogImpl, FileSaveDialogImpl,
    FolderPickerDialogImpl, MessageDialogImpl,
};
use crate::message_dialog::MessageDialogResult;
use crate::{FileDialog, FileHandle, MessageDialog};
use std::path::PathBuf;
impl FilePickerDialogImpl for FileDialog {
    fn pick_file(self) -> Option<PathBuf> { None }
    fn pick_files(self) -> Option<Vec<PathBuf>> { None }
}
impl FolderPickerDialogImpl for FileDialog {
    fn pick_folder(self) -> Option<PathBuf> { None }
    fn pick_folders(self) -> Option<Vec<PathBuf>> { None }
}
impl FileSaveDialogImpl for FileDialog {
    fn save_file(self) -> Option<PathBuf> { None }
}
impl AsyncFilePickerDialogImpl for FileDialog {
    fn pick_file_async(self) -> DialogFutureType<Option<FileHandle>> { Box::pin(async { None }) }
    fn pick_files_async(self) -> DialogFutureType<Option<Vec<FileHandle>>> { Box::pin(async { None }) }
}
impl AsyncFolderPickerDialogImpl for FileDialog {
    fn pick_folder_async(self) -> DialogFutureType<Option<FileHandle>> { Box::pin(async { None }) }
    fn pick_folders_async(self) -> DialogFutureType<Option<Vec<FileHandle>>> { Box::pin(async { None }) }
}
impl AsyncFileSaveDialogImpl for FileDialog {
    fn save_file_async(self) -> DialogFutureType<Option<FileHandle>> { Box::pin(async { None }) }
}
impl MessageDialogImpl for MessageDialog {
    fn show(self) -> MessageDialogResult { MessageDialogResult::Cancel }
}
impl AsyncMessageDialogImpl for MessageDialog {
    fn show_async(self) -> DialogFutureType<MessageDialogResult> { Box::pin(async { MessageDialogResult::Cancel }) }
}
EOF
  python3 - "$RFD/src/backend.rs" "$RFD/build.rs" <<'PY'
import sys
p=sys.argv[1]; s=open(p).read()
s=s.replace('''#[cfg(target_arch = "wasm32")]
mod wasm;''','''#[cfg(target_arch = "wasm32")]
mod wasm;
#[cfg(target_os = "hermit")]
mod nvp;''')
open(p,'w').write(s)
p=sys.argv[2]; s=open(p).read()
s=s.replace('''        ("wasm32", _) => {}''','''        ("wasm32", _) => {}
        (_, "hermit") => {}''')
open(p,'w').write(s)
print("  rfd: nvp backend added")
PY
fi

# ---------------------------------------------------------------------------
# 5) rustls-platform-verifier: pure-Rust webpki root store for hermit.
# ---------------------------------------------------------------------------
RPV="$REG/rustls-platform-verifier-0.7.1"
if [ -d "$RPV" ] && ! grep -q 'target_os = "hermit"' "$RPV/src/verification/mod.rs"; then
  python3 - "$RPV" <<'PY'
import sys
R=sys.argv[1]
p=R+"/src/verification/mod.rs"; s=open(p).read()
s=s.replace('any(unix, target_arch = "wasm32"),\n    not(target_os = "android"),','any(unix, target_arch = "wasm32", target_os = "hermit"),\n    not(target_os = "android"),')
open(p,'w').write(s)
p=R+"/src/verification/others.rs"; s=open(p).read()
s=s.replace('#[cfg(target_arch = "wasm32")]\n        {\n            root_store.add_parsable_certificates(','#[cfg(any(target_arch = "wasm32", target_os = "hermit"))]\n        {\n            root_store.add_parsable_certificates(')
open(p,'w').write(s)
p=R+"/Cargo.toml"; s=open(p).read()
a='''[target.'cfg(target_arch = "wasm32")'.dependencies.webpki-root-certs]
version = "1"'''
s=s.replace(a,a+'''

[target.'cfg(target_os = "hermit")'.dependencies.webpki]
version = "0.103"
default-features = false
package = "rustls-webpki"

[target.'cfg(target_os = "hermit")'.dependencies.webpki-root-certs]
version = "1"''')
open(p,'w').write(s)
print("  rustls-platform-verifier: hermit backend added")
PY
fi

# ---------------------------------------------------------------------------
# 6) ring: compile the pregenerated x86_64 ELF assembly for hermit.  Without
#    this, rustls pulls in ring but its asm symbols stay undefined at link.
# ---------------------------------------------------------------------------
RING="$REG/ring-0.17.14"
if [ -f "$RING/build.rs" ] && ! grep -q 'force-include every pregenerated' "$RING/build.rs"; then
  python3 - "$RING" <<'PY'
import sys
p=sys.argv[1]+"/build.rs"; s=open(p).read()
s=s.replace('const LINUX_ABI: &[&str] = &[\n',
            'const LINUX_ABI: &[&str] = &[\n    "hermit", // NVP: reuse the ELF x86_64 assembly backend\n',1)
old='    let core_srcs = sources_for_arch(&target.arch)'
new='''    // NVP/hermit: force-include every pregenerated x86_64 ELF assembly file.
    let asm_srcs: Vec<PathBuf> = if target.arch == X86_64 {
        let mut forced: Vec<PathBuf> = std::fs::read_dir(generated_dir)
            .ok().into_iter().flatten()
            .filter_map(|e| e.ok().map(|e| e.path()))
            .filter(|p| p.file_name().and_then(|n| n.to_str())
                .map_or(false, |n| n.ends_with("-elf.S") && n.contains("x86_64")))
            .collect();
        forced.sort();
        if !forced.is_empty() { forced } else { asm_srcs }
    } else { asm_srcs };

    let core_srcs = sources_for_arch(&target.arch)'''
s=s.replace(old,new,1)
open(p,'w').write(s)
print("  ring: forced pregenerated x86_64 ELF asm for hermit")
PY
fi

echo "all third-party patches applied."
