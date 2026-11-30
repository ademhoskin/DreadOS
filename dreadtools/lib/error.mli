(** Exit codes and the one exception that carries them.

    The exit code is the whole contract a workflow subcommand sees: a gate that
    skipped is a success, a gate that disproved its claim is not, and a missing
    prerequisite is told apart from a broken invocation (EX_CONFIG). *)

type exit_code = Pass | Fail | Usage | Missing

val to_int : exit_code -> int
(** [to_int Pass = 0], [Fail = 1], [Usage = 2], [Missing = 78]. *)

exception Tool_error of exit_code * string
(** The tool-error path: the only exception the program expects to escape.
    Functions report ordinary failures by raising it; anything else reaching the
    top is a bug and is reported as an internal error with exit 2. *)

val usage : string -> exn
(** The caller asked for something the tool cannot do (exit 2). *)

val fail : string -> exn
(** The gate ran and disproved its claim (exit 1). *)

val missing : string -> exn
(** A prerequisite is absent from the machine (exit 78, EX_CONFIG). *)
