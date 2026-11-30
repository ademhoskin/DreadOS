(** Subprocess helpers.

    No shell is involved: a command is an argv, so a path with a space or a
    quote is passed through unchanged. Every child runs in {!Tree.root}, so a
    relative path in a workflow subcommand and a relative path here mean the
    same file, and captured output is forced to the C locale so parsing does not
    depend on the caller's. *)

type result = {
  status : int;  (** Decoded by {!decode_wait_status}; [-1] when unknown. *)
  output : string;
      (** stdout and stderr interleaved, as a pipe delivers them. *)
}

val run_checked : string list -> unit
(** Inherited output; a non-zero status raises [Error.Tool_error] with
    {!Error.Fail}, naming the command and its status. *)

val capture : string list -> result
(** stdout and stderr captured together. A child that cannot start raises
    [Error.Tool_error] with {!Error.Usage}. *)

type capture
(** A started capture, for running several children at once. *)

val start_capture : string list -> capture
(** Start a child with stdout and stderr captured, without waiting for it. The
    child's error pipe is drained first, so a child that cannot start raises
    [Error.Tool_error] with {!Error.Usage} here rather than at
    {!finish_capture}. The caller must eventually pass the result to
    {!finish_capture}; until then the child's pipe is open and the child may
    block when it fills. *)

val finish_capture : capture -> result
(** Read the captured output to end of file, then wait for the child and decode
    its status. *)

val run_inherited : string list -> int
(** Inherited output; the decoded exit status, [-1] when the child cannot start.
*)

val run_redirected : string list -> string -> int
(** Inherited stdin from [/dev/null], stdout and stderr redirected to the log
    path. Raises {!Error.Usage} when the log cannot be opened. *)

val on_path : string -> bool
(** True when [binary] names an executable regular file in [$PATH]. *)

val decode_wait_status : Unix.process_status -> int
(** [WEXITED n] is [n], [WSIGNALED s] is [128 + s] with [s] converted from
    OCaml's negative [Sys.signal] encoding to the POSIX number Linux x86-64
    reports, [WSTOPPED] is [-1]. This is the only signal decoder in the harness.
*)

exception Child_failure of string
(** Internal: a failure raised in the forked child before it execs. Exposed so
    the child-error pipe can be tested without a helper binary. *)
