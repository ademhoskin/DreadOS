#pragma once

/// @file death.hpp
/// @brief Shared helper for trap tests: does this code kill the process?
///
/// A trap cannot be observed in-process — the process is gone. The pattern is
/// always the same: fork, take the trapping path in the child, and report
/// whether it died by a signal. It lives here because four suites need it, and
/// four copies of a fork/waitpid pair is four places to get the wait status
/// wrong.

#include <cstdlib>

#include <sys/wait.h>
#include <unistd.h>

namespace dreadstd_test
{
/// Runs `body` in a child process.
///
/// @param body the code expected to trap
/// @return whether the child died by a signal; `false` also when the fork fails
template<typename F> auto dies_by_signal(F body) -> bool
{
    pid_t const pid = fork();
    if (pid < 0)
    {
        return false;
    }

    if (pid == 0)
    {
        body();
        std::_Exit(0);  // reached only if the trap did not fire
    }

    int status = 0;
    waitpid(pid, &status, 0);
    return WIFSIGNALED(status) != 0;
}
}  // namespace dreadstd_test
