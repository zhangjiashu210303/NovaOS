use std::fs;
use std::path::PathBuf;
use std::time::{SystemTime, UNIX_EPOCH};

use nvp::{self, Resource};

#[test]
fn pack_verify_and_unpack_round_trip() {
    let mut dir = std::env::temp_dir();
    let stamp = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    dir.push(format!("nvp-roundtrip-{}-{}", std::process::id(), stamp));

    let payload = b"MZ\x90\x00a tiny PE stand-in";
    let manifest = br#"{"id":"it","name":"Integration","version":"1.0"}"#;
    let resources = vec![
        Resource::new("readme.txt", b"first resource"),
        Resource::new("second.bin", &[0u8, 1, 2, 3]),
    ];
    let bytes = nvp::pack(&nvp::PackOptions {
        manifest,
        payload,
        resources: &resources,
        build_time: 123,
    })
    .unwrap();

    let report = nvp::verify(&bytes).unwrap();
    assert!(report.ok, "{:?}", report.problems);
    assert_eq!(report.name, "Integration");

    let files = nvp::unpack(&bytes, &dir).unwrap();
    assert!(files.iter().any(|f| f == "readme.txt"));
    assert_eq!(fs::read(dir.join("payload.exe")).unwrap(), payload);
    assert_eq!(fs::read(dir.join("second.bin")).unwrap(), vec![0, 1, 2, 3]);

    fs::remove_dir_all(PathBuf::from(&dir)).unwrap();
}
