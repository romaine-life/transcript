// The Rust crate side by side with the Go (ATT-98): TestCompare writes generated
// transcripts and the Go's answers over them into CMP_DIR, for the Rust crate's compare
// test (rust/src/compare.rs) to read and compare. Skipped unless CMP_DIR is set; README.md
// says how to run it.

package transcript

import (
	"encoding/hex"
	"encoding/json"
	"fmt"
	"math/rand/v2"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"unicode/utf8"
)

// cmpAnswer is one call's answer. Text is hex so that what Go returns is compared byte
// for byte, never through JSON's own repair of a string.
type cmpAnswer struct {
	File  string   `json:"file"`
	Op    string   `json:"op"`
	Arg   int64    `json:"arg"`
	Texts []string `json:"texts"`
	Next  int64    `json:"next"`
	Err   string   `json:"err"`
}

// Odd pieces a string is made of: quotes, backslashes, escapes Go repairs, control
// characters, line feeds and carriage returns, a slash or angle bracket that makes a
// prompt Claude Code's own, spaces Go trims, invalid UTF-8, non-ASCII and astral text.
var cmpPieces = []string{
	"", "a", "word", " ", "  ", "\t", "\n", "\r\n", "\r", "/", "/clear", "<", "<task-notification>",
	"\\\"", "\\\\", "\\n", "\\u0000", "\\ud800", "\\udc00", "\\ud83d\\ude00", "\\u2028", "\\u00e9",
	"\u00e9", "\u2028", "\u3000", "\u00a0", "\u0085", "\u200b", "\u180e", "\u1680", "\v", "\f",
	"\U0001f600", "\xff", "\xc3", "\xed\xa0\x80", "\x01", "\x7f",
}

func cmpString(r *rand.Rand) string {
	var b strings.Builder
	for n := r.IntN(5); n > 0; n-- {
		p := cmpPieces[r.IntN(len(cmpPieces))]
		// A raw control character, quote or line break is invalid inside a JSON
		// string: it stays sometimes, to make a damaged line.
		if (p == "\n" || p == "\r\n" || p == "\r" || p == "\t" || p == "\x01") && r.IntN(4) != 0 {
			p = map[string]string{"\n": "\\n", "\r\n": "\\r\\n", "\r": "\\r", "\t": "\\t", "\x01": "\\u0001"}[p]
		}
		b.WriteString(p)
	}
	return b.String()
}

// cmpValue is a JSON value of any kind, or a string most of the time.
func cmpValue(r *rand.Rand, str func() string) string {
	switch r.IntN(10) {
	case 0:
		return "null"
	case 1:
		return []string{"true", "false"}[r.IntN(2)]
	case 2:
		return []string{"0", "-1", "1e3", "2.5", "1e400"}[r.IntN(5)]
	case 3:
		return "{}"
	case 4:
		return "[]"
	default:
		return `"` + str() + `"`
	}
}

var cmpTypes = []string{"user", "assistant", "system", "summary", "", "User", "ASSISTANT"}

// cmpContent is a message's content: a string, a list of blocks, or something else.
func cmpContent(r *rand.Rand) string {
	switch r.IntN(8) {
	case 0, 1, 2:
		return `"` + cmpString(r) + `"`
	case 3, 4, 5:
		var blocks []string
		for n := r.IntN(4); n > 0; n-- {
			kind := []string{"text", "text", "text", "thinking", "tool_use", "tool_result", "Text", ""}[r.IntN(8)]
			var fields []string
			if r.IntN(8) != 0 {
				key := []string{"type", "Type", "TYPE", "tYpe"}[r.IntN(4)]
				fields = append(fields, fmt.Sprintf(`"%s":"%s"`, key, kind))
			}
			if r.IntN(6) != 0 {
				key := []string{"text", "Text", "TEXT"}[r.IntN(3)]
				fields = append(fields, fmt.Sprintf(`"%s":%s`, key, cmpValue(r, func() string { return cmpString(r) })))
			}
			if r.IntN(4) == 0 {
				fields = append(fields, `"content":"tool output"`)
			}
			r.Shuffle(len(fields), func(i, j int) { fields[i], fields[j] = fields[j], fields[i] })
			block := "{" + strings.Join(fields, ",") + "}"
			if r.IntN(15) == 0 {
				block = cmpValue(r, func() string { return cmpString(r) })
			}
			blocks = append(blocks, block)
		}
		return "[" + strings.Join(blocks, ",") + "]"
	default:
		return cmpValue(r, func() string { return cmpString(r) })
	}
}

// cmpLine is one transcript line: a record with each field present, missing, null or of
// the wrong type, sometimes damaged or cut short.
func cmpLine(r *rand.Rand) string {
	var fields []string
	if r.IntN(10) != 0 {
		fields = append(fields, `"type":"`+cmpTypes[r.IntN(len(cmpTypes))]+`"`)
	} else if r.IntN(2) == 0 {
		fields = append(fields, `"type":`+cmpValue(r, func() string { return "user" }))
	}
	if r.IntN(3) == 0 {
		fields = append(fields, `"cwd":`+cmpValue(r, func() string { return `D:\\repos\\` + cmpString(r) }))
	}
	for _, key := range []string{"isMeta", "isSidechain"} {
		switch r.IntN(8) {
		case 0:
			fields = append(fields, `"`+key+`":true`)
		case 1:
			fields = append(fields, `"`+key+`":false`)
		case 2:
			fields = append(fields, `"`+key+`":`+cmpValue(r, func() string { return "true" }))
		}
	}
	switch r.IntN(12) {
	case 0:
	case 1:
		fields = append(fields, `"message":`+cmpValue(r, func() string { return "hi" }))
	case 2:
		fields = append(fields, `"message":{}`)
	default:
		key := []string{"content", "content", "content", "Content"}[r.IntN(4)]
		fields = append(fields, `"message":{"role":"x","`+key+`":`+cmpContent(r)+`}`)
	}
	if r.IntN(10) == 0 {
		fields = append(fields, `"uuid":"`+cmpString(r)+`"`)
	}
	r.Shuffle(len(fields), func(i, j int) { fields[i], fields[j] = fields[j], fields[i] })
	s := "{" + strings.Join(fields, ",") + "}"
	switch r.IntN(30) {
	case 0:
		s = s[:r.IntN(len(s))]
	case 1:
		s += " junk"
	case 2:
		s = "  " + s + "\t"
	case 3:
		s = "[" + s + "]"
	case 4:
		s = ""
	}
	return s
}

// cmpTranscript is a generated transcript's bytes.
func cmpTranscript(r *rand.Rand, i int) []byte {
	var b strings.Builder
	eol := "\n"
	if i%7 == 3 {
		eol = "\r\n"
	}
	for n := r.IntN(25); n > 0; n-- {
		b.WriteString(cmpLine(r))
		if r.IntN(40) == 0 {
			b.WriteString("\r\n")
		} else {
			b.WriteString(eol)
		}
	}
	if r.IntN(3) == 0 {
		// A line still being written.
		b.WriteString(cmpLine(r))
	}
	switch i % 50 {
	case 10:
		// Past the first 2 MB, which Messages reads.
		pad := `{"type":"user","message":{"content":"` + strings.Repeat("x", 1000) + `"}}` + "\n"
		return []byte(strings.Repeat(pad, (2<<20)/len(pad)+3) + b.String())
	case 20:
		// A line longer than Messages' scanner holds, then more.
		return []byte(`{"type":"user","message":{"content":"` + strings.Repeat("y", 2<<20) + `"}}` + "\n" + b.String())
	case 30:
		// A line just short of the scanner's 2 MB, ending the read without a line feed.
		long := `{"type":"assistant","message":{"content":"` + strings.Repeat("z", (2<<20)-100) + `"}}`
		return []byte(b.String() + long)
	}
	return []byte(b.String())
}

func hexes(texts []string) []string {
	out := []string{}
	for _, s := range texts {
		out = append(out, hex.EncodeToString([]byte(s)))
	}
	return out
}

func errText(err error) string {
	if err == nil {
		return ""
	}
	return err.Error()
}

func TestCompare(t *testing.T) {
	dir := os.Getenv("CMP_DIR")
	if dir == "" {
		t.Skip("CMP_DIR not set")
	}
	files := filepath.Join(dir, "files")
	if err := os.MkdirAll(files, 0o755); err != nil {
		t.Fatal(err)
	}
	r := rand.New(rand.NewPCG(98, 52))
	var names []string
	for i := range 415 {
		name := fmt.Sprintf("%03d.jsonl", i)
		if err := os.WriteFile(filepath.Join(files, name), cmpTranscript(r, i), 0o644); err != nil {
			t.Fatal(err)
		}
		names = append(names, name)
	}
	// A folder and a file that isn't there.
	if err := os.MkdirAll(filepath.Join(files, "folder.jsonl"), 0o755); err != nil {
		t.Fatal(err)
	}
	names = append(names, "folder.jsonl", "missing.jsonl")

	var answers []cmpAnswer
	for _, name := range names {
		path := filepath.Join(files, name)
		data, _ := os.ReadFile(path)
		for _, max := range []int{0, 1, 3, 1000} {
			answers = append(answers, cmpAnswer{File: name, Op: "messages", Arg: int64(max), Texts: hexes(Messages(path, max))})
		}
		// From the start, a line's start, mid-line, the end, past the end, before the start.
		froms := []int64{0, int64(len(data)), int64(len(data)) + 5, -1}
		if i := strings.IndexByte(string(data), '\n'); i >= 0 {
			froms = append(froms, int64(i+1))
		}
		if len(data) > 0 {
			froms = append(froms, int64(r.IntN(len(data))))
		}
		for _, from := range froms {
			var got []string
			next, err := Read(path, from, func(s string) { got = append(got, s) })
			answers = append(answers, cmpAnswer{File: name, Op: "read", Arg: from, Texts: hexes(got), Next: next, Err: errText(err)})
		}
		reply, cwd, err := LastReply(path)
		answers = append(answers, cmpAnswer{File: name, Op: "last_reply", Texts: hexes([]string{reply, cwd}), Err: errText(err)})
	}
	// Typed over every string Read and Messages handed back, and odd strings besides.
	seen := map[string]bool{}
	var prompts []string
	for _, a := range answers {
		for _, h := range a.Texts {
			b, _ := hex.DecodeString(h)
			if !seen[string(b)] {
				seen[string(b)] = true
				prompts = append(prompts, string(b))
			}
		}
	}
	for range 500 {
		prompts = append(prompts, strings.ReplaceAll(cmpString(r), `\`, ""))
	}
	for _, p := range prompts {
		// Rust takes a prompt as a str, which holds only UTF-8.
		if !utf8.ValidString(p) {
			continue
		}
		answers = append(answers, cmpAnswer{Op: "typed", Texts: hexes([]string{p, Typed(p)})})
	}

	out, err := os.Create(filepath.Join(dir, "go.jsonl"))
	if err != nil {
		t.Fatal(err)
	}
	defer out.Close()
	enc := json.NewEncoder(out)
	for _, a := range answers {
		if err := enc.Encode(a); err != nil {
			t.Fatal(err)
		}
	}
	t.Logf("%d transcripts, %d answers written to %s", len(names), len(answers), dir)
}
