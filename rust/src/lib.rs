//! Reads a Claude session's transcript for what was said in it, as the Go package
//! `forgejo.romaine.life/romaine-life/transcript` does: the messages sent, carrying on from
//! where a read stopped, the last reply and the folder it ran in, and a prompt as it was
//! typed. Each line is read as Go's `json.Unmarshal` reads it (gojson), so the same lines
//! count and the same are skipped.

use std::fs::File;
use std::io::{BufRead, BufReader, Read, Seek, SeekFrom};
use std::path::Path;

use gojson::{Json, RawMessage, go_struct};

go_struct! {
    struct Content as r#"struct { Content json.RawMessage "json:\"content\"" }"# {
        pub content: RawMessage = "content" as "json.RawMessage",
    }
}

go_struct! {
    struct Line as "transcript.line" {
        pub r#type: String = "type" as "string",
        pub cwd: String = "cwd" as "string",
        pub is_meta: bool = "isMeta" as "bool",
        pub is_sidechain: bool = "isSidechain" as "bool",
        pub message: Content = "message" as r#"struct { Content json.RawMessage "json:\"content\"" }"#,
    }
}

go_struct! {
    struct Block as "struct { Type string; Text string }" {
        pub r#type: String = "Type" as "string",
        pub text: String = "Text" as "string",
    }
}

/// A failure, worded as Go's error is: a file that won't open reads `open <path>: <why>`.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Error(String);

impl std::fmt::Display for Error {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.0)
    }
}

impl std::error::Error for Error {}

/// Go's `*PathError`: `<op> <path>: <the system's words>`, as Go words them: Windows' own
/// message, or on Linux the C library's in lower case, with no error number after it.
fn path_error(op: &str, path: &Path, e: &std::io::Error) -> Error {
    let text = e.to_string();
    let mut why = text
        .split(" (os error")
        .next()
        .unwrap_or_default()
        .to_string();
    if cfg!(not(windows)) {
        let mut c = why.chars();
        why = match c.next() {
            Some(first) => first.to_lowercase().chain(c).collect(),
            None => String::new(),
        };
    }
    Error(format!("{op} {}: {why}", path.display()))
}

/// A line as Go's `json.Unmarshal` reads it into the line record, or none when Go would
/// fail it.
fn parse(b: &[u8]) -> Option<Line> {
    gojson::unmarshal::<Line>(b).ok()
}

/// A prompt as Nelson typed it, or "" for a slash command or what Claude Code submits as a
/// prompt itself: a background task's notification, a command's output.
pub fn typed(prompt: &str) -> String {
    let p = prompt.trim();
    if p.starts_with('/') || p.starts_with('<') {
        return String::new();
    }
    p.to_string()
}

/// A message's words, and whether it held nothing else.
fn text(content: &RawMessage) -> (String, bool) {
    match &content.0 {
        // Go's Unmarshal of a nil RawMessage fails both ways.
        None => (String::new(), false),
        Some(Json::String(s)) => (s.to_string(), true),
        // Null unmarshals into a string as nothing, without an error.
        Some(Json::Null) => (String::new(), true),
        Some(_) => match gojson::from_raw::<Vec<Block>>(content) {
            Err(_) => (String::new(), false),
            Ok(blocks) => {
                let mut s = String::new();
                let mut pure = true;
                for b in blocks {
                    if b.r#type == "text" {
                        s.push_str(&b.text);
                    } else {
                        pure = false;
                    }
                }
                (s, pure)
            }
        },
    }
}

/// The lines of `data` as Go's `bufio.Scanner` gives them: split at line feeds, a carriage
/// return before one dropped, and a last line with no line feed given too, unless it is
/// longer than the scanner's buffer of `max`, where Go's scanner stops.
fn scan_lines(data: &[u8], max: usize) -> Vec<&[u8]> {
    let mut out = Vec::new();
    let mut rest = data;
    while !rest.is_empty() {
        match rest.iter().position(|&c| c == b'\n') {
            Some(i) if i < max => {
                let line = &rest[..i];
                out.push(line.strip_suffix(b"\r").unwrap_or(line));
                rest = &rest[i + 1..];
            }
            Some(_) => break,
            None => {
                if rest.len() < max {
                    out.push(rest.strip_suffix(b"\r").unwrap_or(rest));
                }
                break;
            }
        }
    }
    out
}

/// Up to `max` messages sent in a transcript, whatever they hold, read from its first 2 MB.
pub fn messages(path: impl AsRef<Path>, max: usize) -> Vec<String> {
    const LIMIT: usize = 2 << 20;
    let Ok(f) = File::open(path) else {
        return Vec::new();
    };
    let mut data = Vec::new();
    // A read that fails part-way ends the scan where it failed, as it does Go's scanner.
    let _ = f.take(LIMIT as u64).read_to_end(&mut data);
    let mut messages = Vec::new();
    for line in scan_lines(&data, LIMIT) {
        if messages.len() >= max {
            break;
        }
        let Some(e) = parse(line) else { continue };
        if e.r#type != "user" || e.is_meta {
            continue;
        }
        let (s, pure) = text(&e.message.content);
        if !pure {
            continue;
        }
        let m = s.trim();
        if !m.is_empty() {
            messages.push(m.to_string());
        }
    }
    messages
}

/// Passes each thing Nelson typed and Claude wrote, from the byte offset `from` on, to `f`,
/// and returns the offset to carry on from. A line still being written waits for the next
/// read. A file shorter than `from` was replaced, and is read from its start.
pub fn read(path: impl AsRef<Path>, from: i64, mut f: impl FnMut(&str)) -> Result<i64, Error> {
    let path = path.as_ref();
    let mut from = from;
    // Go opens a folder on Windows, reads its size as 0, and fails only on reading it,
    // which ends the read quietly; Rust refuses to open one there.
    let folder = cfg!(windows) && path.is_dir();
    let mut file = if folder {
        None
    } else {
        Some(File::open(path).map_err(|e| path_error("open", path, &e))?)
    };
    let size = match &file {
        Some(f) => f
            .metadata()
            .map_err(|e| path_error("GetFileInformationByHandle", path, &e))?
            .len(),
        None => 0,
    };
    if (size as i64) < from {
        from = 0;
    }
    if from < 0 {
        // The system's refusal of a seek before the file's start, as Go meets it.
        let code = if cfg!(windows) { 131 } else { 22 };
        return Err(path_error(
            "seek",
            path,
            &std::io::Error::from_raw_os_error(code),
        ));
    }
    let Some(mut file) = file.take() else {
        return Ok(from);
    };
    file.seek(SeekFrom::Start(from as u64))
        .map_err(|e| path_error("seek", path, &e))?;
    let mut r = BufReader::with_capacity(64 << 10, file);
    loop {
        let mut b = Vec::new();
        match r.read_until(b'\n', &mut b) {
            Ok(_) if b.last() == Some(&b'\n') => {}
            // The end, part of a line still being written, or a failed read.
            _ => return Ok(from),
        }
        from += b.len() as i64;
        let Some(e) = parse(&b) else { continue };
        if e.is_meta || e.is_sidechain {
            continue;
        }
        let (s, pure) = text(&e.message.content);
        if (e.r#type == "assistant" && !s.is_empty())
            || (e.r#type == "user" && pure && !typed(&s).is_empty())
        {
            f(&s);
        }
    }
}

/// The last thing Claude wrote in a transcript, and the folder the session ran in then.
pub fn last_reply(path: impl AsRef<Path>) -> Result<(String, String), Error> {
    let path = path.as_ref();
    if cfg!(windows) && path.is_dir() {
        return Ok((String::new(), String::new()));
    }
    let file = File::open(path).map_err(|e| path_error("open", path, &e))?;
    let mut r = BufReader::with_capacity(64 << 10, file);
    let (mut reply, mut cwd) = (String::new(), String::new());
    loop {
        let mut b = Vec::new();
        let read = r.read_until(b'\n', &mut b);
        if !b.is_empty()
            && let Some(e) = parse(&b)
            && !e.is_meta
            && !e.is_sidechain
        {
            if !e.cwd.is_empty() {
                cwd = e.cwd.clone();
            }
            let (s, _) = text(&e.message.content);
            if e.r#type == "assistant" && !s.trim().is_empty() {
                reply = s.trim().to_string();
            }
        }
        if read.is_err() || b.last() != Some(&b'\n') {
            return Ok((reply, cwd));
        }
    }
}

#[cfg(test)]
mod tests;

#[cfg(test)]
mod compare;
