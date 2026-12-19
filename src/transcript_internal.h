// What the tests reach beside the header: the line scanner.
#ifndef TRANSCRIPT_INTERNAL_H
#define TRANSCRIPT_INTERNAL_H

#include "transcript.h"

// The next line of *rest as Go's bufio.Scanner gives it, taken off *rest: split at a line feed, a
// carriage return before one dropped, and a last line with no line feed given too, unless it is
// longer than the scanner's buffer of max, where Go's scanner stops. false when no line is left.
bool transcript_scan_next(str *rest, size_t max, str *line);

#endif
