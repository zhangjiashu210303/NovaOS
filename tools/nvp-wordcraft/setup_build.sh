#!/usr/bin/env bash
# One-shot setup: make the ORIGINAL 438k-line WordCraft compile to the bare-metal
# NVP target (x86_64-unknown-hermit) with a real (build-std) Rust std.
# No WordCraft .rs source file is modified. Only:
#   - .cargo/config.toml (build-std target + [patch.crates-io] shims)
#   - crates/ui-egui/Cargo.toml (add hermit target dependency branch)
set -euo pipefail
WC="${1:-/workspace/wordcraft-src}"
SHIM="${2:-$(dirname "$0")/shims}"
command -v cargo >/dev/null
rustup toolchain install nightly --component rust-src 2>/dev/null || true

# patch third-party crates; shims are shipped in tools/nvp-wordcraft/shims/
bash "$(dirname "$0")/patch_third_party.sh"
SHIP="$(cd "$(dirname "$0")" && pwd)/shims"
mkdir -p "$SHIM"
[ -d "$SHIM/dirs-sys" ] || cp -a "$SHIP/dirs-sys" "$SHIM/"
[ -d "$SHIM/cap-primitives" ] || cp -a "$SHIP/cap-primitives" "$SHIM/"
[ -d "$SHIM/rustls-platform-verifier" ] || cp -a "$SHIP/rustls-platform-verifier" "$SHIM/"

# wire build config
mkdir -p "$WC/.cargo"
cat > "$WC/.cargo/config.toml" <<EOF
[unstable]
build-std = ["core", "alloc", "std"]
build-std-features = []
[build]
target = "x86_64-unknown-hermit"
[patch.crates-io]
dirs-sys = { path = "$SHIM/dirs-sys" }
cap-primitives = { path = "$SHIM/cap-primitives" }
rustls-platform-verifier = { path = "$SHIM/rustls-platform-verifier" }
EOF

# add hermit dependency branch in ui-egui so native-only deps are still enabled
python3 - "$WC/crates/ui-egui/Cargo.toml" <<'PY'
import sys
p=sys.argv[1]; s=open(p).read()
if 'cfg(target_os = "hermit")' not in s:
    s=s.replace("[target.'cfg(target_arch = \"wasm32\")'.dependencies]",
'''[target.'cfg(target_os = "hermit")'.dependencies]
chrono = { version = "0.4.45", default-features = false, features = ["clock"] }
craft = { workspace = true, features = ["dialogs", "update"] }

[target.'cfg(target_arch = "wasm32")'.dependencies]''')
    open(p,'w').write(s)
PY

echo "setup done; now build with:"
echo "  cd $WC && cargo +nightly build -p wordcraft-ui-egui --lib --release"
