//! `cargo nvp` — build NVP packages from Rust crates, and inspect them.
//!
//! Examples:
//!   cargo nvp pack   -m manifest.json -p APP.EXE -r doc.md=doc.md -o APP.NVP
//!   cargo nvp build  --manifest-path programs/rustwei/Cargo.toml \
//!                    -p programs/build/RUSTWEI.EXE -o esp/NOVAOS/RUSTWEI.NVP
//!   cargo nvp info   esp/NOVAOS/RUSTWEI.NVP
//!   cargo nvp verify esp/NOVAOS/RUSTWEI.NVP
//!   cargo nvp unpack esp/NOVAOS/RUSTWEI.NVP -d out/
//!
//! When installed on PATH as `cargo-nvp`, Cargo invokes it as `cargo nvp ...`.

use std::collections::HashMap;
use std::env;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::ExitCode;

use nvp::json::{self, Value};
use nvp::{cargo_toml, Header};

const VERSION: &str = "0.1.0";

fn help() -> &'static str {
    "cargo-nvp 0.1.0 — NovaOS NVP v1 package tool\n\
     \n\
     Usage: cargo nvp <command> [options]\n\
     \n\
     Commands:\n\
       pack    Package a PE32+ EXE with a JSON manifest\n\
       build   Derive the manifest from Cargo.toml, then package\n\
       info    Print header, manifest and resources\n\
       verify  Check lengths and all CRC-32 checksums\n\
       unpack  Extract manifest.json, payload.exe and resources\n\
     \n\
     pack options:\n\
       -m, --manifest <file>       manifest JSON (needs id, name, version)\n\
       -p, --payload <file>        PE32+ executable\n\
       -r, --resource NAME=<file>  resource (repeatable)\n\
       -o, --output <file>         output .NVP\n\
       --build-time <unix>         header timestamp, default 0\n\
       --set key=value             override a manifest field (repeatable)\n\
     \n\
     build options:\n\
       --manifest-path <file>      Cargo.toml, default ./Cargo.toml\n\
       -p, --payload <file>        built EXE (auto-detected when omitted)\n\
       --target <triple>           Cargo target triple for auto-detection\n\
       --profile <name>            Cargo profile, default release\n\
       -o, --output <file>         output .NVP\n\
       -r, --resource NAME=<file>  resource (repeatable)\n\
       --set key=value             override/add a manifest field (repeatable)\n\
       --build-time <unix>         header timestamp, default 0\n\
     \n\
     info/verify: cargo nvp <command> <package>\n\
     unpack:      cargo nvp unpack <package> [-d <dir>]\n"
}

type Spec = (&'static str, &'static str);

fn parse_options(
    args: &[String],
    specs: &[Spec],
) -> Result<(HashMap<String, Vec<String>>, Vec<String>), String> {
    let mut map: HashMap<String, Vec<String>> = HashMap::new();
    let mut positional = Vec::new();
    let mut i = 0;
    while i < args.len() {
        let arg = &args[i];
        if arg == "--" {
            positional.extend(args[i + 1..].iter().cloned());
            break;
        }
        if let Some(rest) = arg.strip_prefix("--") {
            let (key, inline) = match rest.split_once('=') {
                Some((k, v)) => (k, Some(v.to_string())),
                None => (rest, None),
            };
            let spec = specs
                .iter()
                .find(|(long, _)| *long == key)
                .ok_or_else(|| format!("unknown option --{}", key))?;
            let value = match inline {
                Some(v) => v,
                None => {
                    i += 1;
                    args.get(i)
                        .cloned()
                        .ok_or_else(|| format!("--{} needs a value", key))?
                }
            };
            map.entry(spec.0.to_string()).or_default().push(value);
        } else if arg.starts_with('-') && arg.len() > 1 {
            let short = &arg[1..];
            let spec = specs
                .iter()
                .find(|(_, s)| *s == short)
                .ok_or_else(|| format!("unknown option -{}", short))?;
            i += 1;
            let value = args
                .get(i)
                .cloned()
                .ok_or_else(|| format!("-{} needs a value", short))?;
            map.entry(spec.0.to_string()).or_default().push(value);
        } else {
            positional.push(arg.clone());
        }
        i += 1;
    }
    Ok((map, positional))
}

fn get(map: &HashMap<String, Vec<String>>, key: &str, label: &str) -> Result<String, String> {
    map.get(key)
        .and_then(|v| v.last())
        .cloned()
        .ok_or_else(|| format!("missing required option {}", label))
}

fn all<'a>(map: &'a HashMap<String, Vec<String>>, key: &str) -> Vec<&'a str> {
    map.get(key)
        .map(|v| v.iter().map(String::as_str).collect())
        .unwrap_or_default()
}

fn build_time(map: &HashMap<String, Vec<String>>) -> Result<u32, String> {
    match get_optional(map, "build-time") {
        Some(s) => s
            .parse::<u32>()
            .map_err(|_| format!("invalid --build-time {}", s)),
        None => Ok(0),
    }
}

fn get_optional<'a>(map: &'a HashMap<String, Vec<String>>, key: &str) -> Option<&'a str> {
    map.get(key).and_then(|v| v.last()).map(String::as_str)
}

fn read_resources(specs: &[&str]) -> Result<Vec<nvp::Resource<'static>>, String> {
    let mut out = Vec::new();
    for spec in specs {
        let (name, path) = spec
            .split_once('=')
            .ok_or_else(|| format!("resource must be NAME=FILE, got {:?}", spec))?;
        let data = fs::read(path).map_err(|e| format!("cannot read {}: {}", path, e))?;
        // CLI resources live for the whole process; leaking keeps the packer API
        // borrow-based without adding a second owned resource type.
        let data: &'static [u8] = Box::leak(data.into_boxed_slice());
        out.push(nvp::Resource::new(name.to_string(), data));
    }
    Ok(out)
}

fn parse_sets(sets: &[&str]) -> Result<Vec<(String, String)>, String> {
    sets.iter()
        .map(|s| {
            s.split_once('=')
                .map(|(k, v)| (k.trim().to_string(), v.to_string()))
                .ok_or_else(|| format!("--set expects key=value, got {:?}", s))
        })
        .collect()
}

fn apply_sets(fields: &mut Vec<(String, Value)>, sets: &[(String, String)]) {
    for (key, value) in sets {
        let replacement = Value::String(value.clone());
        if let Some((_, old)) = fields.iter_mut().find(|(k, _)| k == key) {
            *old = replacement;
        } else {
            fields.push((key.clone(), replacement));
        }
    }
}

fn write_output(path: &str, bytes: &[u8]) -> Result<(), String> {
    let path = Path::new(path);
    if let Some(parent) = path.parent() {
        if !parent.as_os_str().is_empty() {
            fs::create_dir_all(parent)
                .map_err(|e| format!("cannot create {}: {}", parent.display(), e))?;
        }
    }
    fs::write(path, bytes).map_err(|e| format!("cannot write {}: {}", path.display(), e))
}

fn load_package(path: &str) -> Result<Vec<u8>, String> {
    fs::read(path).map_err(|e| format!("cannot read {}: {}", path, e))
}

fn cmd_pack(args: &[String]) -> Result<i32, String> {
    let specs: &[Spec] = &[
        ("manifest", "m"),
        ("payload", "p"),
        ("resource", "r"),
        ("output", "o"),
        ("build-time", ""),
        ("set", ""),
    ];
    let (map, _) = parse_options(args, specs)?;
    let manifest_path = get(&map, "manifest", "-m/--manifest")?;
    let payload_path = get(&map, "payload", "-p/--payload")?;
    let output = get(&map, "output", "-o/--output")?;
    let mut manifest =
        fs::read(&manifest_path).map_err(|e| format!("cannot read {}: {}", manifest_path, e))?;
    let sets = parse_sets(&all(&map, "set"))?;
    if !sets.is_empty() {
        let value = json::parse(&manifest)?;
        let mut fields = match value {
            Value::Object(f) => f,
            _ => return Err("manifest must be a JSON object".into()),
        };
        apply_sets(&mut fields, &sets);
        let mut text = String::new();
        json::to_compact(&Value::Object(fields), &mut text);
        manifest = text.into_bytes();
    }
    let payload =
        fs::read(&payload_path).map_err(|e| format!("cannot read {}: {}", payload_path, e))?;
    let resources = read_resources(&all(&map, "resource"))?;
    let bytes = nvp::pack(&nvp::PackOptions {
        manifest: &manifest,
        payload: &payload,
        resources: &resources,
        build_time: build_time(&map)?,
    })
    .map_err(|e| e.to_string())?;
    write_output(&output, &bytes)?;
    println!(
        "packed {}: {} bytes, {} resource(s)",
        output,
        bytes.len(),
        resources.len()
    );
    Ok(0)
}

fn locate_payload(
    pkg: &cargo_toml::CargoPackage,
    cargo_toml: &Path,
    map: &HashMap<String, Vec<String>>,
) -> Result<String, String> {
    let profile = get_optional(map, "profile").unwrap_or("release");
    let mut dir = cargo_toml.parent().unwrap_or(Path::new(".")).to_path_buf();
    dir.push("target");
    if let Some(triple) = get_optional(map, "target") {
        dir.push(triple);
    }
    dir.push(profile);
    for candidate in [format!("{}.exe", pkg.name), pkg.name.clone()] {
        let p = dir.join(candidate);
        if p.is_file() {
            return Ok(p.to_string_lossy().into_owned());
        }
    }
    Err(format!(
        "cannot find built payload in {}; pass -p/--payload explicitly",
        dir.display()
    ))
}

fn cmd_build(args: &[String]) -> Result<i32, String> {
    let specs: &[Spec] = &[
        ("manifest-path", ""),
        ("payload", "p"),
        ("output", "o"),
        ("resource", "r"),
        ("set", ""),
        ("build-time", ""),
        ("target", ""),
        ("profile", ""),
    ];
    let (map, _) = parse_options(args, specs)?;
    let manifest_path = PathBuf::from(get_optional(&map, "manifest-path").unwrap_or("Cargo.toml"));
    let pkg = cargo_toml::parse(&manifest_path)?;
    let payload_path = match get_optional(&map, "payload") {
        Some(p) => p.to_string(),
        None => locate_payload(&pkg, &manifest_path, &map)?,
    };
    let output = get(&map, "output", "-o/--output")?;
    let resources = read_resources(&all(&map, "resource"))?;
    let payload =
        fs::read(&payload_path).map_err(|e| format!("cannot read {}: {}", payload_path, e))?;

    let entry = Path::new(&payload_path)
        .file_name()
        .map(|s| s.to_string_lossy().into_owned())
        .unwrap_or_else(|| payload_path.clone());
    let id = pkg.nvp("id").unwrap_or(&pkg.name);
    let name = pkg.nvp("name").unwrap_or(&pkg.name);
    let version = pkg.nvp("version").unwrap_or(&pkg.version);
    let mut fields: Vec<(String, Value)> = vec![
        ("id".into(), Value::String(id.into())),
        ("name".into(), Value::String(name.into())),
        ("version".into(), Value::String(version.into())),
        ("entry".into(), Value::String(entry)),
    ];
    for (key, value) in [
        ("tagline", pkg.nvp("tagline").or(pkg.description.as_deref())),
        ("license", pkg.nvp("license").or(pkg.license.as_deref())),
        ("homepage", pkg.nvp("homepage").or(pkg.homepage.as_deref())),
        ("color", pkg.nvp("color")),
    ] {
        if let Some(v) = value {
            fields.push((key.into(), Value::String(v.into())));
        }
    }
    if !resources.is_empty() {
        fields.push((
            "resources".into(),
            Value::Array(
                resources
                    .iter()
                    .map(|r| Value::String(r.name.clone()))
                    .collect(),
            ),
        ));
    }
    apply_sets(&mut fields, &parse_sets(&all(&map, "set"))?);

    let mut manifest = String::new();
    json::to_compact(&Value::Object(fields.clone()), &mut manifest);
    let bytes = nvp::pack(&nvp::PackOptions {
        manifest: manifest.as_bytes(),
        payload: &payload,
        resources: &resources,
        build_time: build_time(&map)?,
    })
    .map_err(|e| e.to_string())?;
    write_output(&output, &bytes)?;
    println!(
        "packed {} from {} ({} {}): {} bytes, {} resource(s)",
        output,
        manifest_path.display(),
        name,
        version,
        bytes.len(),
        resources.len()
    );
    Ok(0)
}

fn cmd_info(args: &[String]) -> Result<i32, String> {
    let (_, positional) = parse_options(args, &[])?;
    let path = positional
        .first()
        .ok_or_else(|| "info needs a package path".to_string())?;
    let data = load_package(path)?;
    let h: Header = nvp::read_header(&data).map_err(|e| e.to_string())?;
    println!("package   {}", path);
    println!("format    NVP {} (header {} B)", h.version, h.header_size);
    println!(
        "size      {} bytes ({:.2} MB)",
        data.len(),
        data.len() as f64 / 1048576.0
    );
    println!(
        "payload   {} bytes at 0x{:X}, crc {:08X}",
        h.payload_len, h.payload_off, h.payload_crc
    );
    println!(
        "manifest  {} bytes at 0x{:X}, crc {:08X}",
        h.manifest_len, h.manifest_off, h.manifest_crc
    );
    println!(
        "entry     {}",
        if h.entry_kind == nvp::ENTRY_KIND_PE64 {
            "PE32+ x86-64"
        } else {
            "unknown"
        }
    );
    if h.build_time != 0 {
        println!("build     {} (unix)", h.build_time);
    }
    let man = nvp::manifest_bytes(&data, &h).map_err(|e| e.to_string())?;
    let parsed = json::parse(man)?;
    let mut pretty = String::new();
    json::to_pretty(&parsed, &mut pretty, 2);
    println!("\nmanifest:\n{}", pretty);
    let list = nvp::resources(&data, &h).map_err(|e| e.to_string())?;
    if !list.is_empty() {
        println!("\nresources:");
        for r in list {
            println!(
                "  {:<20} {:>8} bytes  crc {:08X}",
                r.name,
                r.data.len(),
                r.crc
            );
        }
    }
    Ok(0)
}

fn cmd_verify(args: &[String]) -> Result<i32, String> {
    let (_, positional) = parse_options(args, &[])?;
    let path = positional
        .first()
        .ok_or_else(|| "verify needs a package path".to_string())?;
    let data = load_package(path)?;
    let report = nvp::verify(&data).map_err(|e| e.to_string())?;
    if report.ok {
        println!("OK   {} — {} {}", path, report.name, report.version);
        Ok(0)
    } else {
        for problem in &report.problems {
            println!("FAIL {} — {}", path, problem);
        }
        Ok(1)
    }
}

fn cmd_unpack(args: &[String]) -> Result<i32, String> {
    let specs: &[Spec] = &[("dir", "d")];
    let (map, positional) = parse_options(args, specs)?;
    let path = positional
        .first()
        .ok_or_else(|| "unpack needs a package path".to_string())?;
    let data = load_package(path)?;
    let dir = Path::new(get_optional(&map, "dir").unwrap_or("unpacked"));
    let files = nvp::unpack(&data, dir).map_err(|e| e.to_string())?;
    for f in &files {
        println!("  {}", f);
    }
    println!("unpacked to {}", dir.display());
    Ok(0)
}

fn run() -> Result<i32, String> {
    let mut args: Vec<String> = env::args().skip(1).collect();
    // Cargo invokes the binary as `cargo-nvp nvp <args...>`.
    if args.first().map(String::as_str) == Some("nvp") {
        args.remove(0);
    }
    if args.iter().any(|a| a == "--help" || a == "-h") {
        print!("{}", help());
        return Ok(0);
    }
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("cargo-nvp {}", VERSION);
        return Ok(0);
    }
    let command = args.first().cloned().ok_or_else(|| help().to_string())?;
    let rest = &args[1..];
    match command.as_str() {
        "pack" => cmd_pack(rest),
        "build" => cmd_build(rest),
        "info" => cmd_info(rest),
        "verify" => cmd_verify(rest),
        "unpack" => cmd_unpack(rest),
        other => Err(format!("unknown command {:?}\n{}", other, help())),
    }
}

fn main() -> ExitCode {
    match run() {
        Ok(code) => ExitCode::from(code as u8),
        Err(e) => {
            eprintln!("{}", e);
            ExitCode::from(1)
        }
    }
}
