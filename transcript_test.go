package transcript

import (
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
)

const session = `{"type":"user","isMeta":true,"message":{"content":"injected"}}
{"type":"user","message":{"content":"/clear"}}
{"type":"user","message":{"content":"<task-notification>done</task-notification>"}}
{"type":"user","message":{"content":"first"}}
{"type":"assistant","message":{"content":[{"type":"thinking","thinking":"hm"},{"type":"text","text":"reply"},{"type":"tool_use","name":"Bash"}]}}
{"type":"user","message":{"content":[{"type":"tool_result","content":"tool output"}]}}
{"type":"assistant","isSidechain":true,"message":{"content":[{"type":"text","text":"a subagent"}]}}
{"type":"user","message":{"content":[{"type":"text","text":"second"}]}}
`

func write(t *testing.T, content string) string {
	file := filepath.Join(t.TempDir(), "t.jsonl")
	if err := os.WriteFile(file, []byte(content), 0600); err != nil {
		t.Fatal(err)
	}
	return file
}

func TestMessagesAreWhateverWasSent(t *testing.T) {
	file := write(t, session)
	want := []string{"/clear", "<task-notification>done</task-notification>", "first", "second"}
	if got := Messages(file, 4); !slices.Equal(got, want) {
		t.Fatal(got)
	}
	if got := Messages(file, 1); !slices.Equal(got, want[:1]) {
		t.Fatal(got)
	}
	paste := write(t, `{"type":"user","message":{"content":"\n\n<pasted_content id=\"1\">\ntab\n</pasted_content id=\"1\">"}}`+"\n")
	if got := Messages(paste, 1); len(got) != 1 || !strings.HasPrefix(got[0], "<pasted_content") {
		t.Fatal(got)
	}
}

func TestReadCarriesOnWhereItStopped(t *testing.T) {
	file := write(t, session+`{"type":"assistant","message":{"content":"unfinished`)
	var got []string
	at, err := Read(file, 0, func(s string) { got = append(got, s) })
	if err != nil || !slices.Equal(got, []string{"first", "reply", "second"}) {
		t.Fatal(err, got)
	}
	got = nil
	os.WriteFile(file, []byte(session+`{"type":"assistant","message":{"content":"finished"}}`+"\n"), 0600)
	if at, err = Read(file, at, func(s string) { got = append(got, s) }); err != nil || !slices.Equal(got, []string{"finished"}) {
		t.Fatal(err, got)
	}
	got = nil
	os.WriteFile(file, []byte(`{"type":"user","message":{"content":"replaced"}}`+"\n"), 0600)
	if _, err = Read(file, at, func(s string) { got = append(got, s) }); err != nil || !slices.Equal(got, []string{"replaced"}) {
		t.Fatal(err, got)
	}
}

// The last reply is the last thing Claude wrote, and the folder the session ran in then.
func TestLastReply(t *testing.T) {
	path := filepath.Join(t.TempDir(), "t.jsonl")
	os.WriteFile(path, []byte(`{"type":"user","cwd":"D:/a","message":{"content":"go"}}
{"type":"assistant","cwd":"D:/a","message":{"content":[{"type":"text","text":"First."}]}}
{"type":"assistant","cwd":"D:/b","message":{"content":[{"type":"tool_use","name":"Bash"}]}}
{"type":"assistant","isSidechain":true,"message":{"content":[{"type":"text","text":"A subagent."}]}}
{"type":"assistant","cwd":"D:/b","message":{"content":[{"type":"text","text":"  Should I fix it?  "}]}}
`), 0o600)
	reply, cwd, err := LastReply(path)
	if err != nil || reply != "Should I fix it?" || cwd != "D:/b" {
		t.Fatalf("%q %q %v", reply, cwd, err)
	}
}
