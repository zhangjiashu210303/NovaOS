#!/usr/bin/env bash
# Link the ORIGINAL GridCraft spreadsheet UI to a bare-metal NVP image and
# install it into the NovaOS boot ESP, ready to `run GRIDCRAFT.NVP`.
# GridCraft embeds its translations in-crate (i18n/zh.rs), so no CRAFT_I18N_DIR
# hook is needed — unlike WordCraft.
set -euo pipefail
GC=/workspace/gridcraft
NOVA=/workspace/NovaOS
ELF="$GC/target/x86_64-unknown-hermit/release/runner-nvp"
NVP="$NOVA/build-nvp/GRIDCRAFT.NVP"

echo "== [1/3] link GridCraft runner =="
cd "$GC"

# craft-platform (rev 8fa4db64) has a hermit gap: its Worker enum's two variants
# are cfg'd out on bare metal, leaving a non-exhaustive match in Drop(). Inject a
# no-op wildcard arm. Idempotent: safe to run on every build.
python3 - <<'PY'
import glob
for p in glob.glob('/root/.cargo/git/checkouts/craft-libs-*/8fa4db6/crates/platform/src/appearance.rs'):
    s = open(p).read()
    marker = '_ => {} // no platform worker exists on bare-metal hermit'
    if marker in s:
        continue
    needle = '''                    }
                }
            }
        }
    }
}

/// The browser's `prefers-contrast: more` media query'''
    repl = '''                    }
                }
                #[cfg(not(any(unix, windows, target_os = "macos")))]
                _ => {} // no platform worker exists on bare-metal hermit
            }
        }
    }
}

/// The browser's `prefers-contrast: more` media query'''
    if needle in s:
        open(p, 'w').write(s.replace(needle, repl, 1))
        print('patched', p)
PY

# io-extras 0.19 (via craft-offcrypto) lacks a hermit RawFd re-export. Add it.
python3 - <<'PY'
import glob
for p in glob.glob('/root/.cargo/registry/src/*/io-extras-0.19.0/src/os/rustix.rs'):
    s = open(p).read()
    if 'target_os = "hermit"' in s:
        continue
    old = '#[cfg(target_os = "wasi")]\npub use std::os::wasi::io::{AsRawFd, FromRawFd, IntoRawFd, RawFd};'
    new = old + '\n#[cfg(target_os = "hermit")]\npub use std::os::hermit::io::{AsRawFd, FromRawFd, IntoRawFd, RawFd};'
    if old in s:
        open(p, 'w').write(s.replace(old, new, 1))
        print('patched', p)
PY

export RUSTFLAGS="-C link-arg=-T$GC/runner-nvp/link.ld -C link-arg=--build-id=none -C link-arg=-znostart-stop-gc -C relocation-model=pic -C code-model=small -C no-redzone=yes"
cargo +nightly build -p runner-nvp --bin runner-nvp --release

echo "== [2/3] wrap ELF -> NVP v6 =="
file "$ELF"
python3 "$NOVA/tools/mknvp_elf.py" "$ELF" "$NVP" gridcraft-v6 6

echo "== [3/3] install into ESP =="
cp -f "$NVP" "$NOVA/esp/NOVAOS/GRIDCRAFT.NVP"
grep -q "GRIDCRAFT.NVP" "$NOVA/esp/NOVAOS/PROGRAMS.LST" || printf "GRIDCRAFT.NVP\n" >> "$NOVA/esp/NOVAOS/PROGRAMS.LST"
ls -la "$NOVA/esp/NOVAOS/GRIDCRAFT.NVP"
echo "== done: run GRIDCRAFT.NVP =="
