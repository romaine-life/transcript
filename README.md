# transcript

> A library of [ordos](https://forgejo.romaine.life/ix/ix): ordos is its first consumer,
> and what ordos needs decides a change here. Repositories outside ordos use it too, from
> `forgejo.romaine.life/ix/transcript`; what they need comes second.

Reads a Claude session's transcript for what was said in it: the messages sent, carrying on from
where a read stopped, the last reply and the folder it ran in, a prompt as it was typed, and the
tool calls Claude made. claude-pane and tmux-strip read transcripts with it, and owner-guard's
command census reads what agents ran.

It was agent-tools' `transcript` package until shared packages got repositories of their own
([AGT-85](https://openproject.home.romaine.life/wp/AGT-85),
[AHT-258](https://openproject.home.romaine.life/wp/AHT-258)).

## Using it

**C** (`include/transcript.h`, a component of the ix world, ORD-129, ORD-202; it replaced the Rust
crate, which is in this repository's history up to `df46c0e`). A world component builds it in
through Ammon (`--with ix/transcript=<checkout>`, beside ix/base, ix/decl and ix/platform):

```c
#include "transcript.h"

struct buf reply, cwd;
buf_init(&reply, alloc_heap());
buf_init(&cwd, alloc_heap());
struct error err;
if (transcript_last_reply(path, &reply, &cwd, &err) != status_ok) { ... }

int64_t at;
if (transcript_read(path, from, seen, ctx, &at, &err) != status_ok) { ... }
```

| Go | C |
| --- | --- |
| `Messages(path, max)` | `transcript_messages(path, max, a, &list)`; `transcript_list_drop` |
| `Read(path, from, fn)` returning `(int64, error)` | `transcript_read(path, from, seen, ctx, &at, &err)`, `seen(text, ctx)` called for each; on an error `at` is untouched |
| `LastReply(path)` | `transcript_last_reply(path, &reply, &cwd, &err)`, appending to both |
| `Typed(prompt)` | `transcript_typed(prompt)`, a slice of `prompt` |
| (new in C, ORD-1156) | `transcript_tool_calls(path, seen, ctx, &err)`: each tool use, `seen(&call, ctx)` with its id, tool, `input.command`, time, session and folder; owner-guard's command census reads the transcript archive with it |

Each line is a record read with [decl](https://forgejo.romaine.life/ix/decl), its fields all
optional as Go's `json.Unmarshal` left them, so a line Go skipped is skipped; lines are split as
Go's scanner split them. Files are read through [platform](https://forgejo.romaine.life/ix/platform),
and a file that won't open reads as platform's error (`can't open <path>: <why>`). The
differences from the Go and the Rust are listed on
[ORD-202](https://openproject.home.romaine.life/wp/ORD-202).

## Testing

The C suite (pipeline-templates `suites/c`): Ammon builds it and runs `test/transcript_test.c`
under ASan and UBSan (and TSan on Linux), on sample transcripts; clang-tidy and the house checker
read it.

## Shipping

A library: the `release-module` topic tags each merge that changes the code.
