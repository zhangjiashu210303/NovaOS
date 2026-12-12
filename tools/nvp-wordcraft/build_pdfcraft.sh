#!/usr/bin/env bash
# Link the ORIGINAL PdfCraft UI to a bare-metal NVP image and install into ESP.
set -euo pipefail
PC=/workspace/pdfcraft
NOVA=/workspace/NovaOS
ELF="$PC/target/x86_64-unknown-hermit/release/runner-nvp"
NVP="$NOVA/build-nvp/PDFCRAFT.NVP"

echo "== [0/4] fetch deps =="
cd "$PC"
cargo +nightly fetch 2>/dev/null || true

# Hermit compat: craft-platform Worker enum's variants are cfg'd out on bare
# metal -> add a no-op wildcard arm in Drop (idempotent).
python3 - <<'PY'
import glob
for p in glob.glob('/root/.cargo/git/checkouts/craft-libs-*/9888a58/crates/platform/src/appearance.rs'):
    s = open(p).read()
    if 'no platform worker exists' in s:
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
        open(p, 'w').write(s.replace(needle, repl, 1)); print('patched', p)
PY

# Hermit compat: the clipboard's per-platform "offer" module only exists for
# macOS/Windows/unix, but `clipboard/offer/mod.rs` names it unconditionally.
# Add a NovaOS arm (in-process clipboard: no side formats, no owner marker).
python3 - <<'PY'
import glob
OFFER = open('/workspace/NovaOS/tools/nvp-wordcraft/shims/craft-platform-hermit-offer.rs').read()
for d in glob.glob('/root/.cargo/git/checkouts/craft-libs-*/9888a58/crates/platform/src/clipboard/offer'):
    p = d + '/mod.rs'
    s = open(p).read()
    open(d + '/hermit.rs', 'w').write(OFFER)
    if 'mod hermit;' in s:
        continue
    s = s.replace('#[cfg(windows)]\nmod windows;\n',
                  '#[cfg(windows)]\nmod windows;\n#[cfg(target_os = "hermit")]\nmod hermit;\n', 1)
    s = s.replace('#[cfg(windows)]\nuse self::windows as platform;\n',
                  '#[cfg(windows)]\nuse self::windows as platform;\n#[cfg(target_os = "hermit")]\nuse self::hermit as platform;\n', 1)
    s = s.replace('''    #[cfg(any(windows, target_os = "macos"))]
    let holds = named_has;''',
                  '''    #[cfg(any(windows, target_os = "macos"))]
    let holds = named_has;
    #[cfg(target_os = "hermit")]
    let holds = hermit_has;''', 1)
    s = s.replace('''/// Whether `offered`, as Windows and macOS `formats` name the standard formats''',
                  '''/// NovaOS offers no side formats, so nothing else is on offer.
#[cfg(target_os = "hermit")]
fn hermit_has(_offered: &[String], _mime: &str) -> bool {
    false
}

/// Whether `offered`, as Windows and macOS `formats` name the standard formats''', 1)
    open(p, 'w').write(s); print('patched', p)
PY

echo "== [1/4] build the hermit libc surface =="
# AWS-LC (and ring) are C: they need libc symbols a bare-metal image does not
# have. Compile the stub for the same ABI and link it into the runner.
mkdir -p "$NOVA/build-nvp"
cc -c -O2 -fno-builtin -fno-stack-protector -fPIC \
   -o "$NOVA/build-nvp/hermit-libc-stub.o" \
   "$NOVA/tools/nvp-wordcraft/shims/hermit-libc-stub.c"
ar rcs "$NOVA/build-nvp/libhermit-libc-stub.a" "$NOVA/build-nvp/hermit-libc-stub.o"

echo "== [2/4] link PdfCraft runner =="
export RUSTFLAGS="-C link-arg=-T$PC/runner-nvp/link.ld -C link-arg=$NOVA/build-nvp/libhermit-libc-stub.a -C link-arg=--build-id=none -C link-arg=-znostart-stop-gc -C relocation-model=pic -C code-model=small -C no-redzone=yes"
export CRAFT_I18N_DIR="$PC/../wordcraft-src/vendor/craft-i18n"
export CRAFT_I18N_REQUIRED=1
# Force ui-egui build script to embed zh-hans catalogs.
find "$PC/target/x86_64-unknown-hermit/release/build" -maxdepth 1 \
     -type d -name 'pdfcraft-ui-egui-*' -exec rm -rf {} + 2>/dev/null || true
touch "$PC/crates/ui-egui/build.rs" "$PC/crates/ui-egui/src/i18n.rs"
cargo +nightly build -p runner-nvp --bin runner-nvp --release

echo "== [3/4] wrap ELF -> NVP v6 =="
file "$ELF"
python3 "$NOVA/tools/mknvp_elf.py" "$ELF" "$NVP" pdfcraft-v6 6

echo "== [4/4] install into ESP =="
cp -f "$NVP" "$NOVA/esp/NOVAOS/PDFCRAFT.NVP"
grep -q "PDFCRAFT.NVP" "$NOVA/esp/NOVAOS/PROGRAMS.LST" || printf "PDFCRAFT.NVP\n" >> "$NOVA/esp/NOVAOS/PROGRAMS.LST"
ls -la "$NOVA/esp/NOVAOS/PDFCRAFT.NVP"
echo "== done: run PDFCRAFT.NVP =="
