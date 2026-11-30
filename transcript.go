// Package transcript reads a Claude session's transcript for what was said in it.
package transcript

import (
	"bufio"
	"encoding/json"
	"io"
	"os"
	"strings"
)

type line struct {
	Type        string `json:"type"`
	Cwd         string `json:"cwd"`
	IsMeta      bool   `json:"isMeta"`
	IsSidechain bool   `json:"isSidechain"`
	Message     struct {
		Content json.RawMessage `json:"content"`
	} `json:"message"`
}

// Typed is a prompt as Nelson typed it, or "" for a slash command or what Claude Code
// submits as a prompt itself: a background task's notification, a command's output.
func Typed(prompt string) string {
	p := strings.TrimSpace(prompt)
	if strings.HasPrefix(p, "/") || strings.HasPrefix(p, "<") {
		return ""
	}
	return p
}

// text is a message's words, and whether it held nothing else.
func text(content json.RawMessage) (string, bool) {
	var s string
	if json.Unmarshal(content, &s) == nil {
		return s, true
	}
	var blocks []struct{ Type, Text string }
	if json.Unmarshal(content, &blocks) != nil {
		return "", false
	}
	pure := true
	for _, b := range blocks {
		if b.Type == "text" {
			s += b.Text
		} else {
			pure = false
		}
	}
	return s, pure
}

// Messages is up to max messages sent in a transcript, whatever they hold, read from
// its first 2 MB.
func Messages(path string, max int) []string {
	f, err := os.Open(path)
	if err != nil {
		return nil
	}
	defer f.Close()
	var messages []string
	sc := bufio.NewScanner(io.LimitReader(f, 2<<20))
	sc.Buffer(make([]byte, 64<<10), 2<<20)
	for sc.Scan() && len(messages) < max {
		var e line
		if json.Unmarshal(sc.Bytes(), &e) != nil || e.Type != "user" || e.IsMeta {
			continue
		}
		s, pure := text(e.Message.Content)
		if !pure {
			continue
		}
		if m := strings.TrimSpace(s); m != "" {
			messages = append(messages, m)
		}
	}
	return messages
}

// Read passes each thing Nelson typed and Claude wrote, from the byte offset from on, to
// fn, and returns the offset to carry on from. A line still being written waits for the
// next read. A file shorter than from was replaced, and is read from its start.
func Read(path string, from int64, fn func(string)) (int64, error) {
	f, err := os.Open(path)
	if err != nil {
		return from, err
	}
	defer f.Close()
	info, err := f.Stat()
	if err != nil {
		return from, err
	}
	if info.Size() < from {
		from = 0
	}
	if _, err := f.Seek(from, io.SeekStart); err != nil {
		return from, err
	}
	r := bufio.NewReaderSize(f, 64<<10)
	for {
		b, err := r.ReadBytes('\n')
		if err != nil {
			return from, nil
		}
		from += int64(len(b))
		var e line
		if json.Unmarshal(b, &e) != nil || e.IsMeta || e.IsSidechain {
			continue
		}
		switch s, pure := text(e.Message.Content); {
		case e.Type == "assistant" && s != "":
			fn(s)
		case e.Type == "user" && pure && Typed(s) != "":
			fn(s)
		}
	}
}

// LastReply is the last thing Claude wrote in a transcript, and the folder the session
// ran in then.
func LastReply(path string) (reply, cwd string, err error) {
	f, err := os.Open(path)
	if err != nil {
		return "", "", err
	}
	defer f.Close()
	r := bufio.NewReaderSize(f, 64<<10)
	for {
		b, readErr := r.ReadBytes('\n')
		var e line
		if len(b) > 0 && json.Unmarshal(b, &e) == nil && !e.IsMeta && !e.IsSidechain {
			if e.Cwd != "" {
				cwd = e.Cwd
			}
			if s, _ := text(e.Message.Content); e.Type == "assistant" && strings.TrimSpace(s) != "" {
				reply = strings.TrimSpace(s)
			}
		}
		if readErr != nil {
			return reply, cwd, nil
		}
	}
}
