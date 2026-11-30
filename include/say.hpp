#pragma once

namespace nova {

/* One text sink shared by everything that reports to the user.  The text
 * console sets it to a console writer, the desktop terminal sets it to its own
 * line buffer, so apj / usr / calc print in the right window without knowing
 * where they are.  A null sink simply drops the line. */
using SayFn = void (*)(const char* line);

void say_set(SayFn fn);
void say(const char* line);

/* Only the text console can prompt for a password; the desktop terminal just
 * prints what a command already did. */
void say_set_interactive(bool on);
bool say_interactive();

/* Appends a decimal number to `prefix` and says the result. */
void say_num(const char* prefix, long v);

/* Translates an error string (English, ASCII) for the bilingual shell.  Kept
 * trivial: the caller decides when to use it. */
const char* say_tr(const char* key);

}  // namespace nova
