// The Rust's tests (src/tests.rs: the Go package's, carried over one for one, and the line
// scanner's), and the content's edges: null, missing, and white space beyond ASCII.
#include "../src/transcript_internal.h"

#include <test_harness.h>
#include <stdio.h>

#include "platform/core.h"
#include "platform/file.h"

static const char session[] =
    "{\"type\":\"user\",\"isMeta\":true,\"message\":{\"content\":\"injected\"}}\n"
    "{\"type\":\"user\",\"message\":{\"content\":\"/clear\"}}\n"
    "{\"type\":\"user\",\"message\":{\"content\":\"<task-notification>done</task-notification>\"}}\n"
    "{\"type\":\"user\",\"message\":{\"content\":\"first\"}}\n"
    "{\"type\":\"assistant\",\"message\":{\"content\":[{\"type\":\"thinking\",\"thinking\":\"hm\"},{\"type\":\"text\","
    "\"text\":\"reply\"},{\"type\":\"tool_use\",\"name\":\"Bash\"}]}}\n"
    "{\"type\":\"user\",\"message\":{\"content\":[{\"type\":\"tool_result\",\"content\":\"tool output\"}]}}\n"
    "{\"type\":\"assistant\",\"isSidechain\":true,\"message\":{\"content\":[{\"type\":\"text\",\"text\":\"a "
    "subagent\"}]}}\n"
    "{\"type\":\"user\",\"message\":{\"content\":[{\"type\":\"text\",\"text\":\"second\"}]}}\n";

// A file of the test's own in the temporary folder, holding content.
static void write_file(struct buf *path, const char *name, str content) {
    struct buf temp;
    buf_init(&temp, alloc_heap());
    platform_temp_dir(&temp);
    char leaf[96];
    (void)snprintf(leaf, sizeof leaf, "ix-transcript-%u-%s", platform_process_id(), name);
    buf_init(path, alloc_heap());
    platform_path_join(path, buf_str(&temp), str_from(leaf));
    buf_drop(&temp);
    struct error err;
    CHECK(platform_file_write(buf_str(path), content, &err) == status_ok);
}

static void remove_file(struct buf *path) {
    struct error err;
    (void)platform_file_remove(buf_str(path), &err);
    buf_drop(path);
}

// What a read passed on, one string per call.
struct seen {
    struct transcript_list got;
};

static void seen_one(str text, void *ctx) {
    struct seen *s = ctx;
    if (s->got.len == s->got.cap) {
        size_t cap = s->got.cap == 0 ? 8 : s->got.cap * 2;
        s->got.items = s->got.cap == 0 ? ALLOC(alloc_heap(), struct buf, cap)
                                       : ALLOC_RESIZE(alloc_heap(), s->got.items, s->got.cap, cap);
        s->got.cap = cap;
    }
    buf_init(&s->got.items[s->got.len], alloc_heap());
    buf_put(&s->got.items[s->got.len++], text);
}

// The list holds exactly the strings in want.
static void check_list(struct transcript_list *list, const char *const *want, size_t count) {
    EXPECT_EQ(list->len, count);
    for (size_t i = 0; i < count && i < list->len; i++) {
        EXPECT_STR_EQ(buf_str(&list->items[i]), str_from(want[i]));
    }
}

static void seen_reset(struct seen *s) {
    transcript_list_drop(&s->got);
    s->got = (struct transcript_list){.a = alloc_heap()};
}

TEST(messages_are_whatever_was_sent) {
    struct buf file;
    write_file(&file, "messages.jsonl", STR(session));
    static const char *const want[] = {"/clear", "<task-notification>done</task-notification>", "first", "second"};
    struct transcript_list got;
    transcript_messages(buf_str(&file), 4, alloc_heap(), &got);
    check_list(&got, want, 4);
    transcript_list_drop(&got);
    transcript_messages(buf_str(&file), 1, alloc_heap(), &got);
    check_list(&got, want, 1);
    transcript_list_drop(&got);
    remove_file(&file);

    struct buf paste;
    write_file(&paste, "paste.jsonl",
               STR("{\"type\":\"user\",\"message\":{\"content\":\"\\n\\n<pasted_content id=\\\"1\\\">\\ntab\\n</"
                   "pasted_content id=\\\"1\\\">\"}}\n"));
    transcript_messages(buf_str(&paste), 1, alloc_heap(), &got);
    EXPECT_EQ(got.len, 1);
    if (got.len == 1) {
        EXPECT(str_starts_with(buf_str(&got.items[0]), STR("<pasted_content")));
    }
    transcript_list_drop(&got);
    remove_file(&paste);
}

TEST(read_carries_on_where_it_stopped) {
    struct buf text;
    buf_init(&text, alloc_heap());
    buf_put(&text, STR(session));
    buf_put(&text, STR("{\"type\":\"assistant\",\"message\":{\"content\":\"unfinished"));
    struct buf file;
    write_file(&file, "read.jsonl", buf_str(&text));
    struct seen s = {.got = {.a = alloc_heap()}};
    struct error err;
    int64_t at = 0;
    CHECK(transcript_read(buf_str(&file), 0, seen_one, &s, &at, &err) == status_ok);
    static const char *const first[] = {"first", "reply", "second"};
    check_list(&s.got, first, 3);
    EXPECT_EQ(at, (int64_t)sizeof session - 1);
    seen_reset(&s);

    buf_clear(&text);
    buf_put(&text, STR(session));
    buf_put(&text, STR("{\"type\":\"assistant\",\"message\":{\"content\":\"finished\"}}\n"));
    CHECK(platform_file_write(buf_str(&file), buf_str(&text), &err) == status_ok);
    CHECK(transcript_read(buf_str(&file), at, seen_one, &s, &at, &err) == status_ok);
    static const char *const finished[] = {"finished"};
    check_list(&s.got, finished, 1);
    EXPECT_EQ(at, (int64_t)text.len);
    seen_reset(&s);

    // A file shorter than where the read stopped was replaced, and is read from its start.
    CHECK(platform_file_write(buf_str(&file), STR("{\"type\":\"user\",\"message\":{\"content\":\"replaced\"}}\n"),
                              &err) == status_ok);
    CHECK(transcript_read(buf_str(&file), at, seen_one, &s, &at, &err) == status_ok);
    static const char *const replaced[] = {"replaced"};
    check_list(&s.got, replaced, 1);
    seen_reset(&s);

    // An offset before the start is an error, and nothing is read.
    int64_t kept = 7;
    EXPECT(transcript_read(buf_str(&file), -1, seen_one, &s, &kept, &err) == status_failed);
    EXPECT(str_starts_with(error_text(&err), STR("can't seek ")));
    EXPECT_EQ(kept, 7);
    EXPECT_EQ(s.got.len, 0);
    transcript_list_drop(&s.got);
    buf_drop(&text);
    remove_file(&file);
}

// The last reply is the last thing Claude wrote, and the folder the session ran in then.
TEST(last_reply_is_the_last_thing_claude_wrote) {
    struct buf file;
    write_file(&file, "last.jsonl",
               STR("{\"type\":\"user\",\"cwd\":\"D:/a\",\"message\":{\"content\":\"go\"}}\n"
                   "{\"type\":\"assistant\",\"cwd\":\"D:/a\",\"message\":{\"content\":[{\"type\":\"text\",\"text\":"
                   "\"First.\"}]}}\n"
                   "{\"type\":\"assistant\",\"cwd\":\"D:/b\",\"message\":{\"content\":[{\"type\":\"tool_use\","
                   "\"name\":\"Bash\"}]}}\n"
                   "{\"type\":\"assistant\",\"isSidechain\":true,\"message\":{\"content\":[{\"type\":\"text\","
                   "\"text\":\"A subagent.\"}]}}\n"
                   "{\"type\":\"assistant\",\"cwd\":\"D:/b\",\"message\":{\"content\":[{\"type\":\"text\",\"text\":"
                   "\"  Should I fix it?  \"}]}}\n"));
    struct buf reply, cwd;
    buf_init(&reply, alloc_heap());
    buf_init(&cwd, alloc_heap());
    struct error err;
    CHECK(transcript_last_reply(buf_str(&file), &reply, &cwd, &err) == status_ok);
    EXPECT_STR_EQ(buf_str(&reply), STR("Should I fix it?"));
    EXPECT_STR_EQ(buf_str(&cwd), STR("D:/b"));
    buf_drop(&reply);
    buf_drop(&cwd);
    remove_file(&file);
}

// The Rust's a_missing_file_is_gos_error: the error names the file, in platform's words.
TEST(a_missing_file_is_an_error) {
    struct buf temp, path;
    buf_init(&temp, alloc_heap());
    buf_init(&path, alloc_heap());
    platform_temp_dir(&temp);
    char leaf[64];
    (void)snprintf(leaf, sizeof leaf, "ix-transcript-%u-none.jsonl", platform_process_id());
    platform_path_join(&path, buf_str(&temp), str_from(leaf));
    struct seen s = {.got = {.a = alloc_heap()}};
    struct error err;
    int64_t at = 0;
    EXPECT(transcript_read(buf_str(&path), 0, seen_one, &s, &at, &err) == status_failed);
    struct buf want;
    buf_init(&want, alloc_heap());
    buf_put(&want, STR("can't open "));
    buf_put(&want, buf_str(&path));
    buf_put(&want, STR(": "));
    EXPECT(str_starts_with(error_text(&err), buf_str(&want)));
    struct transcript_list got;
    transcript_messages(buf_str(&path), 3, alloc_heap(), &got);
    EXPECT_EQ(got.len, 0);
    struct buf reply, cwd;
    buf_init(&reply, alloc_heap());
    buf_init(&cwd, alloc_heap());
    EXPECT(transcript_last_reply(buf_str(&path), &reply, &cwd, &err) == status_failed);
    buf_drop(&reply);
    buf_drop(&cwd);
    transcript_list_drop(&got);
    transcript_list_drop(&s.got);
    buf_drop(&want);
    buf_drop(&path);
    buf_drop(&temp);
}

// Every line scan_next gives of data, against want.
static void check_scan(str data, size_t max, const char *const *want, size_t count) {
    str rest = data, line;
    size_t n = 0;
    while (transcript_scan_next(&rest, max, &line)) {
        EXPECT(n < count);
        if (n < count) {
            EXPECT_STR_EQ(line, str_from(want[n]));
        }
        n++;
    }
    EXPECT_EQ(n, count);
}

TEST(lines_split_as_gos_scanner_splits_them) {
    static const char *const abc[] = {"a", "b", "c"};
    check_scan(STR("a\r\nb\nc"), 10, abc, 3);
    static const char *const a_empty[] = {"a", ""};
    check_scan(STR("a\n\n"), 10, a_empty, 2);
    // A last line as long as the buffer stops it.
    check_scan(STR("0123456789"), 10, nullptr, 0);
}

TEST(typed_is_a_prompt_as_typed) {
    EXPECT_STR_EQ(transcript_typed(STR("  hi \n")), STR("hi"));
    EXPECT_STR_EQ(transcript_typed(STR(" /clear")), STR(""));
    EXPECT_STR_EQ(transcript_typed(STR("<task-notification>")), STR(""));
    // White space beyond ASCII, as Rust's trim and Go's TrimSpace take it: a no-break space, an
    // ideographic space and a line separator; a zero-width space (not white space) stays.
    EXPECT_STR_EQ(transcript_typed(STR("\xC2\xA0hi\xE3\x80\x80\xE2\x80\xA8")), STR("hi"));
    EXPECT_STR_EQ(transcript_typed(STR("hi\xE2\x80\x8B")), STR("hi\xE2\x80\x8B"));
}

// A null content has no words and nothing else; a missing one fails as Go's read of nothing did.
TEST(null_content_is_pure_and_missing_content_is_not) {
    struct buf file;
    write_file(&file, "null.jsonl",
               STR("{\"type\":\"user\",\"message\":{\"content\":null}}\n"
                   "{\"type\":\"assistant\",\"message\":{\"content\":null}}\n"
                   "{\"type\":\"assistant\",\"cwd\":\"D:/c\",\"message\":{}}\n"
                   "{\"type\":\"user\",\"message\":null,\"isMeta\":null}\n"
                   "not json\n"
                   "{\"type\":\"user\",\"message\":{\"content\":7}}\n"
                   "{\"type\":\"user\",\"message\":{\"content\":\"kept\"}}\n"));
    struct transcript_list got;
    transcript_messages(buf_str(&file), 10, alloc_heap(), &got);
    static const char *const kept[] = {"kept"};
    check_list(&got, kept, 1);
    transcript_list_drop(&got);
    struct buf reply, cwd;
    buf_init(&reply, alloc_heap());
    buf_init(&cwd, alloc_heap());
    struct error err;
    CHECK(transcript_last_reply(buf_str(&file), &reply, &cwd, &err) == status_ok);
    EXPECT_STR_EQ(buf_str(&reply), STR(""));
    EXPECT_STR_EQ(buf_str(&cwd), STR("D:/c"));
    buf_drop(&reply);
    buf_drop(&cwd);
    remove_file(&file);
}

// What a tool-call read passed on: each call's fields joined by |, one string per call.
static void tool_seen(const struct transcript_tool_call *call, void *ctx) {
    struct buf line;
    buf_init(&line, alloc_heap());
    const str parts[] = {call->id, call->tool, call->command, call->timestamp, call->session, call->cwd};
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        if (i > 0) {
            buf_put_byte(&line, '|');
        }
        buf_put(&line, parts[i]);
    }
    seen_one(buf_str(&line), ctx);
    buf_drop(&line);
}

// Every tool use in a transcript is passed on with its line's time, session and folder: several in
// one message, a subagent's, a tool with no command and a last line with no line feed. A result
// naming its use, text and lines that don't read pass nothing.
TEST(tool_calls_are_each_tool_use) {
    struct buf file;
    write_file(&file, "tools.jsonl",
               STR("{\"type\":\"user\",\"message\":{\"content\":\"run it\"}}\n"
                   "{\"type\":\"assistant\",\"timestamp\":\"2026-12-12T10:00:00.000Z\",\"sessionId\":\"s1\","
                   "\"cwd\":\"D:\\repos\",\"message\":{\"content\":[{\"type\":\"text\",\"text\":\"ok\"},"
                   "{\"type\":\"tool_use\",\"id\":\"toolu_1\",\"name\":\"Bash\",\"input\":{\"command\":\"git status "
                   "&& ls\",\"description\":\"d\"}},{\"type\":\"tool_use\",\"id\":\"toolu_2\",\"name\":\"Read\","
                   "\"input\":{\"file_path\":\"x\"}}]}}\n"
                   "{\"type\":\"user\",\"message\":{\"content\":[{\"type\":\"tool_result\",\"tool_use_id\":"
                   "\"toolu_1\",\"content\":\"\\\"type\\\":\\\"tool_use\\\"\"}]}}\n"
                   "not json, \"type\":\"tool_use\"\n"
                   "{\"type\":\"assistant\",\"message\":{\"content\":\"\\\"type\\\":\\\"tool_use\\\"\"}}\n"
                   "{\"type\":\"assistant\",\"isSidechain\":true,\"timestamp\":\"2026-12-12T10:01:00Z\","
                   "\"sessionId\":\"s1\",\"message\":{\"content\":[{\"type\":\"tool_use\",\"id\":\"toolu_3\","
                   "\"name\":\"PowerShell\",\"input\":{\"command\":7}},{\"type\":\"tool_use\",\"id\":\"toolu_4\","
                   "\"name\":\"PowerShell\",\"input\":{\"command\":\"Get-ChildItem\"}}]}}"));
    struct seen s = {.got = {.a = alloc_heap()}};
    struct error err;
    CHECK(transcript_tool_calls(buf_str(&file), tool_seen, &s, &err) == status_ok);
    static const char *const want[] = {
        "toolu_1|Bash|git status && ls|2026-12-12T10:00:00.000Z|s1|D:\repos",
        "toolu_2|Read||2026-12-12T10:00:00.000Z|s1|D:\repos",
        "toolu_3|PowerShell||2026-12-12T10:01:00Z|s1|",
        "toolu_4|PowerShell|Get-ChildItem|2026-12-12T10:01:00Z|s1|",
    };
    check_list(&s.got, want, 4);
    seen_reset(&s);
    remove_file(&file);
    // A missing file is an error, as a read's is.
    EXPECT(transcript_tool_calls(STR("no-such-transcript.jsonl"), tool_seen, &s, &err) == status_failed);
    EXPECT_EQ(s.got.len, 0);
    transcript_list_drop(&s.got);
}
