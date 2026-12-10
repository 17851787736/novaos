#pragma once

namespace nova {

/* 1.0 commands.  Shared by the shell (main.cpp) and the desktop terminal
 * (gui.cpp): the command table entries in main.cpp point straight here, and
 * the terminal window calls the same functions, so `apj` behaves identically
 * in both. */
void cmd10_apj(int argc, char** argv);
void cmd10_usr(int argc, char** argv);
void cmd10_su(int argc, char** argv);
void cmd10_whoami(int argc, char** argv);
void cmd10_calc(int argc, char** argv);
void cmd10_net(int argc, char** argv);
void cmd10_assoc(int argc, char** argv);
void cmd10_open(int argc, char** argv);

/* runs one line through the normal command table (main.cpp) */
void shell_exec_line(char* line);

}  // namespace nova
