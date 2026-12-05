# transcript

> A library of [ordos](https://forgejo.romaine.life/ordos/ordos): ordos is its first consumer,
> and what ordos needs decides a change here. Repositories outside ordos use it too, from
> `forgejo.romaine.life/ordos/transcript`; what they need comes second.

Reads a Claude session's transcript for what was said in it: the messages sent, carrying on from
where a read stopped, the last reply and the folder it ran in, and a prompt as it was typed.
claude-pane and tmux-strip read transcripts with it.

It was agent-tools' `transcript` package until shared packages got repositories of their own
([AGT-85](https://openproject.home.romaine.life/wp/AGT-85),
[AHT-258](https://openproject.home.romaine.life/wp/AHT-258)).

## Using it

```text
require forgejo.romaine.life/ordos/transcript v0.1.0
```

```go
import "forgejo.romaine.life/ordos/transcript"

reply, cwd, err := transcript.LastReply(path)
```

**Rust** (`transcript`, by git tag): a Rust crate (`rust/`) beside the Go module with the
same behaviour, taken as [netclient](https://forgejo.romaine.life/ordos/netclient) is.
The Go goes when its last Go user has converted
([ATT-52](https://openproject.home.romaine.life/wp/ATT-52),
[ATT-98](https://openproject.home.romaine.life/wp/ATT-98)).

```toml
transcript = { git = "https://forgejo.romaine.life/ordos/transcript", tag = "v…" }
```

```rust
let (reply, cwd) = transcript::last_reply(path)?;
let at = transcript::read(path, from, |text| seen.push(text.to_string()))?;
```

| Go | Rust |
| --- | --- |
| `Messages(path, max)` | `messages(path, max)` |
| `Read(path, from, fn)` returning `(int64, error)` | `read(path, from, f) -> Result<i64, Error>` (on an error, Go's offset is the one passed in) |
| `LastReply(path)` | `last_reply(path) -> Result<(reply, cwd), Error>` |
| `Typed(prompt)` | `typed(prompt)` |

Each line is read as Go's `json.Unmarshal` reads it, through
[gojson](https://forgejo.romaine.life/ordos/gojson), so a line Go skips is skipped;
lines are split as Go's scanner splits them; a file that won't open reads as Go's error.
Measured against the Go side by side on 415 generated transcripts, a folder and a missing
file (ordinary lines; every field null, missing or of the wrong type; keys in other cases;
damaged and partial lines; CRLF; invalid UTF-8 and lone surrogates; files over 2 MB; a
line over 2 MB): all 5,274 answers of `Messages` at four limits, `Read` from up to six
offsets, `LastReply` and `Typed` are identical, text compared byte for byte. Linux was not
compared side by side; its tests run in CI.

## Testing

`go test ./...` and `cargo test`, on sample transcripts.

The side-by-side comparison is kept in the repository and runs only when `CMP_DIR` names an
empty folder: the Go writes the transcripts and its answers there, then the Rust runs the
same calls and prints every difference.

```text
CMP_DIR=<folder> go test -run TestCompare .
CMP_DIR=<folder> cargo test compare -- --nocapture
```

## Shipping

A library: the `release-module` topic in
[pipeline-templates](https://forgejo.romaine.life/romaine-life/pipeline-templates)' `fleet.json`
tags each merge that changes the code, and every fleet repository whose `go.mod` requires it
gets a take-up. Forgejo pushes it to its public GitHub copy, which `proxy.golang.org` serves to
builds outside CI.
