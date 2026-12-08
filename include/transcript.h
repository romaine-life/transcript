// Reads a Claude session's transcript for what was said in it: the messages sent, carrying on from
// where a read stopped, the last reply and the folder it ran in, and a prompt as it was typed.
// Each line is a JSON record read with decl; a line that doesn't read as one is skipped.
#ifndef TRANSCRIPT_H
#define TRANSCRIPT_H

#include "base.h"

// Messages, each owned by the list.
struct transcript_list {
    struct allocator *a;
    struct buf *items;
    size_t len;
    size_t cap;
};

// Up to max messages sent in a transcript, whatever they hold, read from its first 2 MB, into out
// (from a). A file that won't open has none.
void transcript_messages(str path, size_t max, struct allocator *a, struct transcript_list *out);
void transcript_list_drop(struct transcript_list *list);

// Passes each thing Nelson typed and Claude wrote, from the byte offset from on, to seen, and sets
// *at to the offset to carry on from. A line still being written waits for the next read. A file
// shorter than from was replaced, and is read from its start. text lasts only for the call.
STATUS enum status transcript_read(str path, int64_t from, void (*seen)(str text, void *ctx), void *ctx, int64_t *at,
                                   struct error *err);

// The last thing Claude wrote in a transcript, and the folder the session ran in then, appended to
// reply and cwd.
STATUS enum status transcript_last_reply(str path, struct buf *reply, struct buf *cwd, struct error *err);

// A prompt as Nelson typed it (trimmed, within prompt), or "" for a slash command or what Claude
// Code submits as a prompt itself: a background task's notification, a command's output.
str transcript_typed(str prompt);

#endif
