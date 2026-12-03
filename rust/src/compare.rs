//! The crate side by side with the Go package (ATT-98). The Go's `TestCompare` writes
//! generated transcripts and its answers over them into `CMP_DIR`; this test runs the same
//! calls through the Rust, prints how many it compared and every difference, and writes
//! its own answers beside the Go's. With no `CMP_DIR` it returns at once, so `cargo test`
//! passes over it. The README says how to run it.

use std::io::Write;

use super::*;

#[derive(serde::Deserialize, serde::Serialize, PartialEq, Debug, Clone)]
struct Answer {
    file: String,
    op: String,
    arg: i64,
    texts: Vec<String>,
    next: i64,
    err: String,
}

fn hex(s: &str) -> String {
    s.bytes().map(|b| format!("{b:02x}")).collect()
}

fn unhex(s: &str) -> Vec<u8> {
    (0..s.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(&s[i..i + 2], 16).unwrap())
        .collect()
}

fn run(files: &std::path::Path, go: &Answer) -> Answer {
    let path = files.join(&go.file);
    let mut a = Answer {
        file: go.file.clone(),
        op: go.op.clone(),
        arg: go.arg,
        texts: Vec::new(),
        next: 0,
        err: String::new(),
    };
    match go.op.as_str() {
        "messages" => {
            a.texts = messages(&path, go.arg as usize)
                .iter()
                .map(|s| hex(s))
                .collect()
        }
        "read" => {
            let mut got = Vec::new();
            match read(&path, go.arg, |s| got.push(hex(s))) {
                Ok(next) => a.next = next,
                // Go returns the offset it was given beside an error.
                Err(e) => (a.next, a.err) = (go.arg, e.to_string()),
            }
            a.texts = got;
        }
        "last_reply" => match last_reply(&path) {
            Ok((reply, cwd)) => a.texts = vec![hex(&reply), hex(&cwd)],
            Err(e) => (a.texts, a.err) = (vec![String::new(), String::new()], e.to_string()),
        },
        "typed" => {
            let p = String::from_utf8(unhex(&go.texts[0])).expect("Go writes only UTF-8 prompts");
            a.texts = vec![hex(&p), hex(&typed(&p))];
        }
        op => panic!("unknown op {op}"),
    }
    a
}

#[test]
fn compare_with_go() {
    let Some(dir) = std::env::var("CMP_DIR").ok().filter(|d| !d.is_empty()) else {
        return;
    };
    let dir = std::path::Path::new(&dir);
    let files = dir.join("files");
    let go = std::fs::read_to_string(dir.join("go.jsonl")).expect("run the Go's TestCompare first");
    let mut out = std::fs::File::create(dir.join("rust.jsonl")).unwrap();
    let (mut count, mut differ) = (0, 0);
    for line in go.lines() {
        let go: Answer = serde_json::from_str(line).unwrap();
        let rust = run(&files, &go);
        writeln!(out, "{}", serde_json::to_string(&rust).unwrap()).unwrap();
        count += 1;
        if rust != go {
            differ += 1;
            println!(
                "DIFFERENT {} {} {}\n  go:   {go:?}\n  rust: {rust:?}",
                go.op, go.file, go.arg
            );
        }
    }
    println!("compared {count} answers with the Go's: {differ} different");
    assert!(count > 0, "no answers in go.jsonl");
    assert_eq!(differ, 0, "answers differ from the Go's");
}
