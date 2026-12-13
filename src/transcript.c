// A Claude session's transcript, read a line at a time. Each line is a record read with decl; the
// fields are all optional, so a line missing any of them still reads, as Go's json.Unmarshal let
// it, and a line that isn't such a record is skipped.
#include "transcript_internal.h"

#include "decl.h"
#include "platform/file.h"

// A line's message: its content kept as JSON text, since it is either a string or a list of
// blocks. Empty when the line had none; "null" when it was null, which reads as no words.
#define TRANSCRIPT_CONTENT(X) X(raw, content, "content", .flags = DECL_DEFAULT)
DECL_RECORD(transcript_content, TRANSCRIPT_CONTENT);
DECL_DESCRIBE(transcript_content, TRANSCRIPT_CONTENT);

#define TRANSCRIPT_LINE(X)                                                                                         \
    X(opt(string), type, "type")                                                                                   \
    X(opt(string), cwd, "cwd")                                                                                     \
    X(opt(bool), is_meta, "isMeta")                                                                                \
    X(opt(bool), is_sidechain, "isSidechain")                                                                      \
    X(opt(record(transcript_content)), message, "message")
DECL_RECORD(transcript_line, TRANSCRIPT_LINE);
DECL_DESCRIBE(transcript_line, TRANSCRIPT_LINE);

// One block of a message's content: thinking, text, a tool's use or result.
#define TRANSCRIPT_BLOCK(X) X(opt(string), type, "type") X(opt(string), text, "text")
DECL_RECORD(transcript_block, TRANSCRIPT_BLOCK);
DECL_DESCRIBE(transcript_block, TRANSCRIPT_BLOCK);

// The content, read again as what it is: wrapped in a record of one field, since decl reads
// records.
#define TRANSCRIPT_BLOCKS(X) X(list(record(transcript_block)), blocks, "b")
DECL_RECORD(transcript_blocks, TRANSCRIPT_BLOCKS);
DECL_DESCRIBE(transcript_blocks, TRANSCRIPT_BLOCKS);

#define TRANSCRIPT_WORDS(X) X(string, words, "s")
DECL_RECORD(transcript_words, TRANSCRIPT_WORDS);
DECL_DESCRIBE(transcript_words, TRANSCRIPT_WORDS);

enum : size_t {
    TRANSCRIPT_CHUNK = 64 << 10,      // what each read of the file asks for
    TRANSCRIPT_MESSAGES_MAX = 2 << 20, // how much of a file transcript_messages reads
};

static const str transcript_none = {"", 0};

// ---- Words

// The code point at s[at] and its length in bytes, or 0 for a byte that doesn't start one. Only
// what white space needs is read: one to three bytes.
static uint32_t trim_decode(str s, size_t at, size_t *len) {
    unsigned char b0 = (unsigned char)s.ptr[at];
    *len = 0;
    if (b0 < 0x80) {
        *len = 1;
        return b0;
    }
    size_t n = (b0 & 0xE0) == 0xC0 ? 2 : ((b0 & 0xF0) == 0xE0 ? 3 : 0);
    if (n == 0 || s.len - at < n) {
        return 0;
    }
    uint32_t c = b0 & (n == 2 ? 0x1Fu : 0x0Fu);
    for (size_t i = 1; i < n; i++) {
        unsigned char b = (unsigned char)s.ptr[at + i];
        if ((b & 0xC0) != 0x80) {
            return 0;
        }
        c = (c << 6) | (b & 0x3Fu);
    }
    if (c < (n == 2 ? 0x80u : 0x800u)) {
        return 0; // overlong
    }
    *len = n;
    return c;
}

// Unicode's White_Space, as Rust's char::is_whitespace and Go's unicode.IsSpace read it.
static bool trim_space(uint32_t c) {
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

str transcript_trim(str s) {
    size_t start = 0, end = s.len;
    while (start < end) {
        size_t len;
        uint32_t c = trim_decode(s, start, &len);
        if (len == 0 || !trim_space(c)) {
            break;
        }
        start += len;
    }
    while (end > start) {
        size_t at = end - 1;
        while (at > start && end - at < 3 && ((unsigned char)s.ptr[at] & 0xC0) == 0x80) {
            at--;
        }
        size_t len;
        uint32_t c = trim_decode(s, at, &len);
        if (len != end - at || !trim_space(c)) {
            break;
        }
        end = at;
    }
    return str_slice(s, start, end - start);
}

str transcript_typed(str prompt) {
    str p = transcript_trim(prompt);
    if (p.len > 0 && (p.ptr[0] == '/' || p.ptr[0] == '<')) {
        return transcript_none;
    }
    return p;
}

// ---- Lines

bool transcript_scan_next(str *rest, size_t max, str *line) {
    if (rest->len == 0) {
        return false;
    }
    size_t i = str_find(*rest, STR("\n"));
    if (i >= max) {
        // A line the scanner's buffer can't hold, or a last one as long as it: Go's scanner stops.
        *rest = str_slice(*rest, rest->len, 0);
        return false;
    }
    str found = str_slice(*rest, 0, i);
    if (str_ends_with(found, STR("\r"))) {
        found.len--;
    }
    *line = found;
    *rest = str_slice(*rest, i < rest->len ? i + 1 : rest->len, rest->len);
    return true;
}

// A line read into l, or false when it isn't a line record (l then owns nothing).
static bool line_parse(str text, struct transcript_line *l) {
    struct error err;
    return decl_json_read(&transcript_line_decl, text, l, alloc_heap(), &err) == status_ok;
}

static str line_type(const struct transcript_line *l) {
    return l->type.some ? buf_str(&l->type.value) : transcript_none;
}

// Whether a line is one Claude Code wrote for itself (isMeta) or a subagent's (isSidechain).
static bool line_aside(const struct transcript_line *l) {
    return (l->is_meta.some && l->is_meta.value) || (l->is_sidechain.some && l->is_sidechain.value);
}

// The content as a value of type, read from the JSON text in a record of one field named key.
static bool text_as(const struct decl_type *type, const char *key, str content, void *value) {
    struct buf json;
    buf_init(&json, alloc_heap());
    buf_format(&json, "{\"%s\":", key);
    buf_put(&json, content);
    buf_put_byte(&json, '}');
    struct error err;
    bool ok = decl_json_read(type, buf_str(&json), value, alloc_heap(), &err) == status_ok;
    buf_drop(&json);
    return ok;
}

// A message's words, appended to out, and whether it held nothing else.
static bool line_text(const struct transcript_line *l, struct buf *out) {
    str content = l->message.some ? buf_str(&l->message.value.content) : transcript_none;
    if (content.len == 0) {
        return false; // no content: Go read none, and its words failed both ways
    }
    if (str_eq(content, STR("null"))) {
        return true; // null reads into a string as nothing, without an error
    }
    if (content.ptr[0] == '"') {
        struct transcript_words w;
        if (!text_as(&transcript_words_decl, "s", content, &w)) {
            return false;
        }
        buf_put(out, buf_str(&w.words));
        decl_drop(&transcript_words_decl, &w);
        return true;
    }
    struct transcript_blocks b;
    if (!text_as(&transcript_blocks_decl, "b", content, &b)) {
        return false;
    }
    bool pure = true;
    for (size_t i = 0; i < b.blocks.len; i++) {
        const struct transcript_block *block = &b.blocks.items[i];
        if (block->type.some && str_eq(buf_str(&block->type.value), STR("text"))) {
            if (block->text.some) {
                buf_put(out, buf_str(&block->text.value));
            }
        } else {
            pure = false;
        }
    }
    decl_drop(&transcript_blocks_decl, &b);
    return pure;
}

// Calls each for every line of file from where it is, line feed and all, then for a last part with
// none when partial is set. A failed read ends it as the end does.
static void each_line(struct platform_file file, bool partial, void (*each)(str line, void *ctx), void *ctx) {
    char *chunk = ALLOC(alloc_heap(), char, TRANSCRIPT_CHUNK);
    struct buf line;
    buf_init(&line, alloc_heap());
    for (;;) {
        size_t got = 0;
        struct error err;
        if (platform_file_read_some(file, chunk, TRANSCRIPT_CHUNK, &got, &err) != status_ok || got == 0) {
            break;
        }
        str rest = {chunk, got};
        while (rest.len > 0) {
            size_t i = str_find(rest, STR("\n"));
            if (i == rest.len) {
                buf_put(&line, rest);
                break;
            }
            buf_put(&line, str_slice(rest, 0, i + 1));
            rest = str_slice(rest, i + 1, rest.len);
            each(buf_str(&line), ctx);
            buf_clear(&line);
        }
    }
    if (partial && line.len > 0) {
        each(buf_str(&line), ctx);
    }
    buf_drop(&line);
    ALLOC_DROP(alloc_heap(), chunk, TRANSCRIPT_CHUNK);
}

// ---- Messages

static void list_push(struct transcript_list *list, str s) {
    if (list->len == list->cap) {
        size_t cap = list->cap == 0 ? 8 : list->cap * 2;
        list->items = list->cap == 0 ? ALLOC(list->a, struct buf, cap)
                                     : ALLOC_RESIZE(list->a, list->items, list->cap, cap);
        list->cap = cap;
    }
    struct buf *b = &list->items[list->len++];
    buf_init(b, list->a);
    buf_put(b, s);
}

void transcript_list_drop(struct transcript_list *list) {
    for (size_t i = 0; i < list->len; i++) {
        buf_drop(&list->items[i]);
    }
    if (list->cap > 0) {
        ALLOC_DROP(list->a, list->items, list->cap);
    }
    *list = (struct transcript_list){.a = list->a};
}

void transcript_messages(str path, size_t max, struct allocator *a, struct transcript_list *out) {
    *out = (struct transcript_list){.a = a};
    struct platform_file file;
    struct error err;
    if (platform_file_open(path, platform_open_read, &file, &err) != status_ok) {
        return;
    }
    struct buf data;
    buf_init(&data, alloc_heap());
    // A read that fails part-way ends the scan where it failed, as it does Go's scanner.
    while (data.len < TRANSCRIPT_MESSAGES_MAX) {
        size_t want = TRANSCRIPT_MESSAGES_MAX - data.len;
        want = want < TRANSCRIPT_CHUNK ? want : TRANSCRIPT_CHUNK;
        buf_reserve(&data, want);
        size_t got = 0;
        if (platform_file_read_some(file, &data.ptr[data.len], want, &got, &err) != status_ok || got == 0) {
            break;
        }
        data.len += got;
    }
    platform_file_close(&file);
    str rest = buf_str(&data), line;
    while (out->len < max && transcript_scan_next(&rest, TRANSCRIPT_MESSAGES_MAX, &line)) {
        struct transcript_line l;
        if (!line_parse(line, &l)) {
            continue;
        }
        if (str_eq(line_type(&l), STR("user")) && !(l.is_meta.some && l.is_meta.value)) {
            struct buf s;
            buf_init(&s, alloc_heap());
            str m = line_text(&l, &s) ? transcript_trim(buf_str(&s)) : transcript_none;
            if (m.len > 0) {
                list_push(out, m);
            }
            buf_drop(&s);
        }
        decl_drop(&transcript_line_decl, &l);
    }
    buf_drop(&data);
}

// ---- Reading on

struct read_on {
    int64_t at;
    void (*seen)(str text, void *ctx);
    void *ctx;
};

static void read_line(str text, void *ctx) {
    struct read_on *r = ctx;
    r->at += (int64_t)text.len;
    struct transcript_line l;
    if (!line_parse(text, &l)) {
        return;
    }
    if (!line_aside(&l)) {
        struct buf s;
        buf_init(&s, alloc_heap());
        bool pure = line_text(&l, &s);
        str type = line_type(&l);
        if ((str_eq(type, STR("assistant")) && s.len > 0) ||
            (str_eq(type, STR("user")) && pure && transcript_typed(buf_str(&s)).len > 0)) {
            r->seen(buf_str(&s), r->ctx);
        }
        buf_drop(&s);
    }
    decl_drop(&transcript_line_decl, &l);
}

STATUS static enum status read_before_start(str path, int64_t from, struct error *err) {
    error_set(err, "can't seek %.*s: offset %lld is before the file's start", (int)path.len, path.ptr,
              (long long)from);
    return status_failed;
}

enum status transcript_read(str path, int64_t from, void (*seen)(str text, void *ctx), void *ctx, int64_t *at,
                            struct error *err) {
#ifdef _WIN32
    // Go opened a folder on Windows, read its size as 0, and failed only on reading it, which
    // ended the read quietly.
    if (platform_is_dir(path)) {
        if (from < 0) {
            return read_before_start(path, from, err);
        }
        *at = 0;
        return status_ok;
    }
#endif
    struct platform_file file;
    if (platform_file_open(path, platform_open_read, &file, err) != status_ok) {
        return status_failed;
    }
    uint64_t size = 0;
    if (platform_file_size(path, &size, err) != status_ok) {
        platform_file_close(&file);
        return status_failed;
    }
    if (from > 0 && size < (uint64_t)from) {
        from = 0;
    }
    if (from < 0) {
        platform_file_close(&file);
        return read_before_start(path, from, err);
    }
    if (platform_file_seek(file, from, err) != status_ok) {
        platform_file_close(&file);
        return status_failed;
    }
    struct read_on r = {.at = from, .seen = seen, .ctx = ctx};
    each_line(file, false, read_line, &r);
    platform_file_close(&file);
    *at = r.at;
    return status_ok;
}

// ---- The last reply

struct last {
    struct buf reply;
    struct buf cwd;
};

static void last_line(str text, void *ctx) {
    struct last *last = ctx;
    struct transcript_line l;
    if (!line_parse(text, &l)) {
        return;
    }
    if (!line_aside(&l)) {
        if (l.cwd.some && l.cwd.value.len > 0) {
            buf_clear(&last->cwd);
            buf_put(&last->cwd, buf_str(&l.cwd.value));
        }
        struct buf s;
        buf_init(&s, alloc_heap());
        (void)line_text(&l, &s);
        str t = transcript_trim(buf_str(&s));
        if (str_eq(line_type(&l), STR("assistant")) && t.len > 0) {
            buf_clear(&last->reply);
            buf_put(&last->reply, t);
        }
        buf_drop(&s);
    }
    decl_drop(&transcript_line_decl, &l);
}

enum status transcript_last_reply(str path, struct buf *reply, struct buf *cwd, struct error *err) {
#ifdef _WIN32
    if (platform_is_dir(path)) {
        return status_ok;
    }
#endif
    struct platform_file file;
    if (platform_file_open(path, platform_open_read, &file, err) != status_ok) {
        return status_failed;
    }
    struct last last;
    buf_init(&last.reply, alloc_heap());
    buf_init(&last.cwd, alloc_heap());
    each_line(file, true, last_line, &last);
    platform_file_close(&file);
    buf_put(reply, buf_str(&last.reply));
    buf_put(cwd, buf_str(&last.cwd));
    buf_drop(&last.reply);
    buf_drop(&last.cwd);
    return status_ok;
}

// ---- Tool calls

// A tool-call line: the fields a call is told of, and its content kept as JSON, read again as
// blocks. Each block's input is kept as JSON too, so a tool whose input holds a command of another
// shape costs that block alone.
#define TRANSCRIPT_TOOL_LINE(X)                                                                                        X(opt(string), timestamp, "timestamp")                                                                             X(opt(string), session, "sessionId")                                                                               X(opt(string), cwd, "cwd")                                                                                         X(opt(record(transcript_content)), message, "message")
DECL_RECORD(transcript_tool_line, TRANSCRIPT_TOOL_LINE);
DECL_DESCRIBE(transcript_tool_line, TRANSCRIPT_TOOL_LINE);

#define TRANSCRIPT_TOOL_BLOCK(X)                                                                                       X(opt(string), type, "type")                                                                                       X(opt(string), id, "id")                                                                                           X(opt(string), name, "name")                                                                                       X(opt(raw), input, "input")
DECL_RECORD(transcript_tool_block, TRANSCRIPT_TOOL_BLOCK);
DECL_DESCRIBE(transcript_tool_block, TRANSCRIPT_TOOL_BLOCK);

#define TRANSCRIPT_TOOL_BLOCKS(X) X(list(record(transcript_tool_block)), blocks, "b")
DECL_RECORD(transcript_tool_blocks, TRANSCRIPT_TOOL_BLOCKS);
DECL_DESCRIBE(transcript_tool_blocks, TRANSCRIPT_TOOL_BLOCKS);

#define TRANSCRIPT_TOOL_INPUT(X) X(opt(string), command, "command")
DECL_RECORD(transcript_tool_input, TRANSCRIPT_TOOL_INPUT);
DECL_DESCRIBE(transcript_tool_input, TRANSCRIPT_TOOL_INPUT);

struct tool_calls {
    void (*seen)(const struct transcript_tool_call *call, void *ctx);
    void *ctx;
};

static str opt_text(const struct buf *b, bool some) {
    return some ? buf_str(b) : transcript_none;
}

static void tool_line(str text, void *ctx) {
    struct tool_calls *t = ctx;
    // Only a line with a tool's use is read: most of a transcript is text and tools' output, and
    // a tool's result names its use as "tool_use_id", never as a block of that type.
    if (str_find(text, STR("\"type\":\"tool_use\"")) == text.len) {
        return;
    }
    struct transcript_tool_line l;
    struct error err;
    if (decl_json_read(&transcript_tool_line_decl, text, &l, alloc_heap(), &err) != status_ok) {
        return;
    }
    str content = l.message.some ? buf_str(&l.message.value.content) : transcript_none;
    struct transcript_tool_blocks b;
    if (content.len > 0 && content.ptr[0] == '[' && text_as(&transcript_tool_blocks_decl, "b", content, &b)) {
        for (size_t i = 0; i < b.blocks.len; i++) {
            const struct transcript_tool_block *block = &b.blocks.items[i];
            if (!block->type.some || !str_eq(buf_str(&block->type.value), STR("tool_use"))) {
                continue;
            }
            struct transcript_tool_input in = {};
            bool has_input = false;
            if (block->input.some && block->input.value.len > 0 && block->input.value.ptr[0] == '{') {
                has_input = decl_json_read(&transcript_tool_input_decl, buf_str(&block->input.value), &in,
                                           alloc_heap(), &err) == status_ok;
            }
            struct transcript_tool_call call = {
                .id = opt_text(&block->id.value, block->id.some),
                .tool = opt_text(&block->name.value, block->name.some),
                .command = has_input ? opt_text(&in.command.value, in.command.some) : transcript_none,
                .timestamp = opt_text(&l.timestamp.value, l.timestamp.some),
                .session = opt_text(&l.session.value, l.session.some),
                .cwd = opt_text(&l.cwd.value, l.cwd.some),
            };
            t->seen(&call, t->ctx);
            if (has_input) {
                decl_drop(&transcript_tool_input_decl, &in);
            }
        }
        decl_drop(&transcript_tool_blocks_decl, &b);
    }
    decl_drop(&transcript_tool_line_decl, &l);
}

enum status transcript_tool_calls(str path, void (*seen)(const struct transcript_tool_call *call, void *ctx),
                                  void *ctx, struct error *err) {
    struct platform_file file;
    if (platform_file_open(path, platform_open_read, &file, err) != status_ok) {
        return status_failed;
    }
    struct tool_calls t = {.seen = seen, .ctx = ctx};
    each_line(file, true, tool_line, &t);
    platform_file_close(&file);
    return status_ok;
}
