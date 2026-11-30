#pragma once

#include <sys/types.h>

// Starts /usr/local/bin/lg-reboot ("poweroff" or "normal") in a child process.
// The child's stdout goes to a nonblocking pipe, so a failed exec can be
// reported by the caller. Returns the child pid, or -1 if it could not start;
// *result_fd receives the pipe read end (-1 on failure, may be closed by the
// caller when the outcome does not matter).
pid_t power_run_helper(bool poweroff, int *result_fd);
