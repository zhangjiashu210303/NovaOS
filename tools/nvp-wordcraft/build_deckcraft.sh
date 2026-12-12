#!/usr/bin/env bash
# Link the ORIGINAL DeckCraft presentation UI to a bare-metal NVP image and
# install into the NovaOS ESP, ready to `run DECKCRAFT.NVP`.
set -euo pipefail
DC=/workspace/deckcraft
NOVA=/workspace/NovaOS
ELF="$DC/target/x86_64-unknown-hermit/release/runner-nvp"
NVP="$NOVA/build-nvp/DECKCRAFT.NVP"

echo "== [0/4] fetch deps =="
cd "$DC"
cargo +nightly fetch 2>/dev/null || true

# Hermit compatibility patches for upstream crates (idempotent).
python3 - <<'PY'
import glob
# craft-platform: Worker enum has all variants cfg'd out on hermit -> add wildcard.
for p in glob.glob('/root/.cargo/git/checkouts/craft-libs-*/82ae596/crates/platform/src/appearance.rs'):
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

echo "== [1/4] link DeckCraft runner =="
export RUSTFLAGS="-C link-arg=-T$DC/runner-nvp/link.ld -C link-arg=--build-id=none -C link-arg=-znostart-stop-gc -C relocation-model=pic -C code-model=small -C no-redzone=yes"
# DeckCraft's craft-i18n hook (LANGUAGES en/de; zh catalog harmless if present).
export CRAFT_I18N_DIR="$DC/../wordcraft-src/vendor/craft-i18n"
cargo +nightly build -p runner-nvp --bin runner-nvp --release

echo "== [2/4] wrap ELF -> NVP v6 =="
file "$ELF"
python3 "$NOVA/tools/mknvp_elf.py" "$ELF" "$NVP" deckcraft-v6 6

echo "== [3/4] install into ESP =="
cp -f "$NVP" "$NOVA/esp/NOVAOS/DECKCRAFT.NVP"
grep -q "DECKCRAFT.NVP" "$NOVA/esp/NOVAOS/PROGRAMS.LST" || printf "DECKCRAFT.NVP\n" >> "$NOVA/esp/NOVAOS/PROGRAMS.LST"
ls -la "$NOVA/esp/NOVAOS/DECKCRAFT.NVP"
echo "== done: run DECKCRAFT.NVP =="
