# transcript

Reads a Claude session's transcript for what was said in it: the messages sent, carrying on from
where a read stopped, the last reply and the folder it ran in, and a prompt as it was typed.
claude-pane and tmux-strip read transcripts with it.

It was agent-tools' `transcript` package until shared packages got repositories of their own
([AGT-85](https://openproject.home.romaine.life/wp/AGT-85),
[AHT-258](https://openproject.home.romaine.life/wp/AHT-258)).

## Using it

```text
require forgejo.romaine.life/romaine-life/transcript v0.1.0
```

```go
import "forgejo.romaine.life/romaine-life/transcript"

reply, cwd, err := transcript.LastReply(path)
```

## Testing

`go test ./...`, on sample transcripts.

## Shipping

A library: the `release-module` topic in
[pipeline-templates](https://forgejo.romaine.life/romaine-life/pipeline-templates)' `fleet.json`
tags each merge that changes the code, and every fleet repository whose `go.mod` requires it
gets a take-up. Forgejo pushes it to its public GitHub copy, which `proxy.golang.org` serves to
builds outside CI.
