// Luau's copy of isocline (extern/isocline), the prompt's line editor, as
// cluau's CMake build patches it: entering and leaving raw mode switch the
// terminal's mode with TCSANOW instead of TCSAFLUSH, so input not read yet
// is kept and a pasted block arrives whole. Those two calls name
// `tty->fd_in`; the restore in the signal handler (`sig_tty->fd_in`) still
// flushes, as there.
#include <string.h>
#include <termios.h>

#define tcsetattr(fd, action, ios) tcsetattr((fd), strcmp(#fd, "tty->fd_in") == 0 ? TCSANOW : (action), (ios))

#include "src/isocline.c"
