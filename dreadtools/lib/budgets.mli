(** Budget files: [key = integer], the unit in the key, [#] starts a comment.
    Every value is a number: an adjective is not a budget. [0] means "not
    recorded yet", so a gate records rather than compares. *)

type t = (string * int64) list
(** The parsed file, key-sorted, as a flat map. *)

val parse : string list -> string -> t
(** [parse lines origin] keeps the file's line numbers in every rejection.
    Raises [Error.Tool_error] with {!Error.Fail} for a malformed line, a bad
    key, a duplicate key, a non-integer or a negative value. The message is
    truncated at the first NUL, because the C++ text reaches the terminal
    through [std::exception::what()] and a [std::string_view] built from a
    [const char*]. *)

val read_file : string -> t
(** Raises {!Error.Missing} when the file cannot be read. *)

val datapath : string -> t

val latency : string -> t
(** The required key sets; raises {!Error.Fail} naming the first absent key. *)

val command : string list -> int
(** [budgets [--check]]: print every budget, check the required keys, and answer
    [PASS] with the file count. *)
