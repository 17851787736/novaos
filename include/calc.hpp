#pragma once

namespace nova {

/* Expression evaluator for the 1.0 calculator: both the shell built-in
 * (`calc 1+2*3`) and the desktop calculator window call this, so a formula
 * typed on the keypad and one typed at the prompt always give the same
 * answer.  Grammar:
 *
 *   expr    := term  { ('+' | '-') term }
 *   term    := power { ('*' | '/' | '%') power }
 *   power   := unary [ '^' power ]            (right associative)
 *   unary   := ('+' | '-') unary | primary
 *   primary := number | '(' expr ')' | func '(' expr ')'
 *   func    := sqrt | abs | sqr
 *
 * Numbers are doubles; no libm, the square root is Newton's method. */
bool calc_eval(const char* expr, double* out, char* err, int errlen);

/* Formats a result the way a pocket calculator would: integers with no
 * decimal point, everything else with up to six decimals, trailing zeros
 * trimmed.  Returns the same buffer for convenience. */
const char* calc_format(char* buf, int cap, double v);

}  // namespace nova
