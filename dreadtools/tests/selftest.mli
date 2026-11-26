(** The ported harness self-test.

    [run dispatch arguments] runs the harness self-test, the frozen golden
    parity cases and the repro regressions. [dispatch] is the binary's real
    command dispatch, so the golden fixtures exercise the same code path as the
    command line. Returns 0 only when every check passed.

    It writes no shared state: the repro cases fork the current binary into a
    throwaway [DREAD_ROOT]. *)

val run : (string list -> int) -> string list -> int
