//! The Go package's tests, carried over one for one, and tests of what the crate keeps of
//! Go's line scanner.

use super::*;

const SESSION: &str = r#"{"type":"user","isMeta":true,"message":{"content":"injected"}}
{"type":"user","message":{"content":"/clear"}}
{"type":"user","message":{"content":"<task-notification>done</task-notification>"}}
{"type":"user","message":{"content":"first"}}
{"type":"assistant","message":{"content":[{"type":"thinking","thinking":"hm"},{"type":"text","text":"reply"},{"type":"tool_use","name":"Bash"}]}}
{"type":"user","message":{"content":[{"type":"tool_result","content":"tool output"}]}}
{"type":"assistant","isSidechain":true,"message":{"content":[{"type":"text","text":"a subagent"}]}}
{"type":"user","message":{"content":[{"type":"text","text":"second"}]}}
"#;

fn write(dir: &tempfile::TempDir, content: &str) -> std::path::PathBuf {
    let file = dir.path().join("t.jsonl");
    std::fs::write(&file, content).unwrap();
    file
}

#[test]
fn messages_are_whatever_was_sent() {
    let dir = tempfile::tempdir().unwrap();
    let file = write(&dir, SESSION);
    let want = [
        "/clear",
        "<task-notification>done</task-notification>",
        "first",
        "second",
    ];
    assert_eq!(messages(&file, 4), want);
    assert_eq!(messages(&file, 1), want[..1]);
    let paste = write(
        &dir,
        &format!(
            "{}\n",
            r#"{"type":"user","message":{"content":"\n\n<pasted_content id=\"1\">\ntab\n</pasted_content id=\"1\">"}}"#
        ),
    );
    let got = messages(&paste, 1);
    assert!(
        got.len() == 1 && got[0].starts_with("<pasted_content"),
        "{got:?}"
    );
}

#[test]
fn read_carries_on_where_it_stopped() {
    let dir = tempfile::tempdir().unwrap();
    let file = write(
        &dir,
        &format!(
            "{SESSION}{}",
            r#"{"type":"assistant","message":{"content":"unfinished"#
        ),
    );
    let mut got = Vec::new();
    let at = read(&file, 0, |s| got.push(s.to_string())).unwrap();
    assert_eq!(got, ["first", "reply", "second"]);
    got.clear();
    std::fs::write(
        &file,
        format!(
            "{SESSION}{}\n",
            r#"{"type":"assistant","message":{"content":"finished"}}"#
        ),
    )
    .unwrap();
    let at = read(&file, at, |s| got.push(s.to_string())).unwrap();
    assert_eq!(got, ["finished"]);
    got.clear();
    std::fs::write(
        &file,
        "{\"type\":\"user\",\"message\":{\"content\":\"replaced\"}}\n",
    )
    .unwrap();
    read(&file, at, |s| got.push(s.to_string())).unwrap();
    assert_eq!(got, ["replaced"]);
}

/// The last reply is the last thing Claude wrote, and the folder the session ran in then.
#[test]
fn last_reply_is_the_last_thing_claude_wrote() {
    let dir = tempfile::tempdir().unwrap();
    let path = write(
        &dir,
        r#"{"type":"user","cwd":"D:/a","message":{"content":"go"}}
{"type":"assistant","cwd":"D:/a","message":{"content":[{"type":"text","text":"First."}]}}
{"type":"assistant","cwd":"D:/b","message":{"content":[{"type":"tool_use","name":"Bash"}]}}
{"type":"assistant","isSidechain":true,"message":{"content":[{"type":"text","text":"A subagent."}]}}
{"type":"assistant","cwd":"D:/b","message":{"content":[{"type":"text","text":"  Should I fix it?  "}]}}
"#,
    );
    assert_eq!(
        last_reply(&path).unwrap(),
        ("Should I fix it?".to_string(), "D:/b".to_string())
    );
}

#[test]
fn a_missing_file_is_gos_error() {
    let dir = tempfile::tempdir().unwrap();
    let path = dir.path().join("none.jsonl");
    let err = read(&path, 0, |_| {}).unwrap_err().to_string();
    assert!(
        err.starts_with(&format!("open {}: ", path.display())) && !err.contains("os error"),
        "{err}"
    );
    assert!(messages(&path, 3).is_empty());
}

#[test]
fn lines_split_as_gos_scanner_splits_them() {
    assert_eq!(scan_lines(b"a\r\nb\nc", 10), [&b"a"[..], b"b", b"c"]);
    assert_eq!(scan_lines(b"a\n\n", 10), [&b"a"[..], b""]);
    assert_eq!(
        scan_lines(b"0123456789", 10),
        Vec::<&[u8]>::new(),
        "a last line as long as the buffer stops it"
    );
}

#[test]
fn typed_is_a_prompt_as_typed() {
    assert_eq!(typed("  hi \n"), "hi");
    assert_eq!(typed(" /clear"), "");
    assert_eq!(typed("<task-notification>"), "");
}
