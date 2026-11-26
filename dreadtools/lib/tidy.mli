(** clang-tidy over the units in a compile database. The database supplies the
    flags, so a file that is not compiled is not tidied; with no database the
    gate says SKIP rather than inventing flags. *)

val units : string -> string list
(** The C/C++ ["file"] entries of a [compile_commands.json], in first-seen
    order. Entries whose suffix is not a clang-tidy unit -- assembly [.S], [.s],
    [.asm] and anything else outside the formatter's C++ family -- are dropped
    before deduplication. *)

val compiler : string -> string
(** The first word of the first ["command"] entry, or [clang++] when the entry
    or the field is absent. *)

val system_includes : string -> string list
(** The absolute, non-framework directories from [compiler -v]. *)

val command : string list -> int
(** [tidy [--compile-commands <path>] [--jobs N]]. Units run in a bounded pool
    of at most [N] children (default: the hardware thread count), each with its
    own captured pipe; the findings are still printed in database order, so the
    output does not depend on completion order. *)
