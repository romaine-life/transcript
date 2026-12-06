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

The crate `transcript` (`rust/`), taken by git tag as
[netclient](https://forgejo.romaine.life/ordos/netclient) is. It was converted from the Go
module ([ATT-52](https://openproject.home.romaine.life/wp/ATT-52),
[ATT-98](https://openproject.home.romaine.life/wp/ATT-98)), which went with
[ORD-50](https://openproject.home.romaine.life/wp/ORD-50) once no Go program imported it;
v0.1.4 is the last tag with it.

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

## Testing

`cargo test`, on sample transcripts.

## Shipping

A library: the `release-module` topic tags each merge that changes the code, and a user takes
the crate by that tag.
