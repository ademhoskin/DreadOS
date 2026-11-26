(** Command dispatch and the single place an exit code is decided. *)

val run : unit -> int
(** Parse [Sys.argv], dispatch, and map a [Tool_error] to its exit code. The
    [Error.exit_code] contract lives in {!Error}; nothing else in the program
    calls [exit]. *)
