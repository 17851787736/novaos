#pragma once

namespace nova {

/* The 1.0 subsystems (apj, accounts, calculator) are used from two terminals:
 * the text console and the desktop terminal.  They print through the say()
 * sink, and when a command needs to ask a question (a password) it goes
 * through these hooks, which the text console installs and the desktop leaves
 * null - a graphical line editor is not a password prompt. */
using ReadLineFn = bool (*)(char* out);
using ReadSecretFn = bool (*)(char* out, int cap, int* was_empty);

extern ReadLineFn io_read_line;
extern ReadSecretFn io_read_secret;

/* Prints an important hint (the console uses yellow), used for the
 * "no password" warning in `usr add`. */
using WarnFn = void (*)(const char* line);
extern WarnFn io_warn;

}  // namespace nova
