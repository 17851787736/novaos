#pragma once

namespace nova {

/* Turns an HTML document into plain text: tags dropped (with the ones that
 * mean "new line" honoured), entities decoded, runs of whitespace folded.
 * Returns the number of bytes written; `out` is NUL-terminated. */
int html_to_text(const char* html, int len, char* out, int max);

}  // namespace nova
