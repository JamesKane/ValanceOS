//! Generates the real manifests, so the test below is of what `machc` writes.
use std::{env, path::Path, process::Command};
fn main() {
    let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
    let out = env::var("OUT_DIR").unwrap();
    let machc = Path::new(&out).join("machc");
    let tool = root.join("tools/machc/machc.rs");
    let s = Command::new("rustc").args(["--edition", "2024", "-O", "-o"]).arg(&machc).arg(&tool).status().unwrap();
    assert!(s.success());
    let s = Command::new(&machc).arg(root.join("machine")).arg(&out).status().unwrap();
    assert!(s.success(), "machc refused the machine descriptions");
    println!("cargo:rerun-if-changed=../../tools/machc/machc.rs");
    println!("cargo:rerun-if-changed=../../machine");
}
