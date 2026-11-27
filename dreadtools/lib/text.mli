(** Text and file-reading primitives shared by the harness.

    These replace the copies that had accumulated in the command modules. The
    semantics are the ones the call sites relied on: byte-oriented {!find_sub},
    a {!trim} that removes only space, tab and carriage return, and two line
    splitters because a trailing newline means different things to a budget file
    and a serial log. *)

val read_file : string -> string
(** [read_file path] is the whole file as a byte string. Raises [Sys_error] when
    the file cannot be opened or read, exactly as [open_in_bin] does. *)

val find_sub : string -> string -> int -> int option
(** [find_sub text needle from] is the first index at or after [from] where
    [needle] occurs in [text], or [None] when it does not. An empty [needle]
    matches at [from] when [from <= String.length text]. A [from] past the end
    returns [None]; a negative [from] raises [Invalid_argument]. No substring is
    allocated. *)

val contains : string -> string -> bool
(** [contains text needle] is [find_sub text needle 0 <> None]. An empty
    [needle] is contained in every string. *)

val count_sub : string -> string -> int
(** [count_sub text needle] counts non-overlapping occurrences. An empty
    [needle] counts zero rather than looping. *)

val replace_all : string -> string -> string -> string
(** [replace_all text needle replacement] replaces every non-overlapping
    occurrence. An empty [needle] returns [text] unchanged, so it cannot loop or
    insert between every byte. *)

val trim : string -> string
(** Removes leading and trailing space, tab and carriage return. Newlines are
    content, not padding, so [String.trim] would change parsing. *)

val split_lines : string -> string list
(** Splits on ['\n'] exactly as [String.split_on_char]. The empty string is
    [[""]] and a trailing newline produces a final empty element. This is the
    serial-log and diff semantics. *)

val lines : string -> string list
(** [lines text] is {!split_lines} with one trailing empty element dropped, and
    the empty string is []. This is the budget-file and clang-tidy-output
    semantics, where a final newline does not add a record. *)
