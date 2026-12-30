(** clang-tidy over the units in one or more compile databases. Each database
    supplies the flags for its own units, so a file that is not compiled is not
    tidied; with no database the gate says SKIP rather than inventing flags. *)

val units : string -> string list
(** The C/C++ ["file"] entries of a [compile_commands.json], in first-seen
    order. Entries whose suffix is not a clang-tidy unit -- assembly [.S], [.s],
    [.asm] and anything else outside the formatter's C++ family -- are dropped
    before deduplication. *)

val compiler : string -> string
(** The first word of the first ["command"] entry, or [clang++] when the entry
    or the field is absent. *)

val strip_pch_flags : string list -> string list
(** Remove CMake's precompiled-header driver flags from a tokenised compile
    command: [-Xclang -include-pch -Xclang <path>], [-include-pch <path>],
    [-include-pch=<path>] and the wrapper [-include .../cmake_pch.hxx] (with or
    without [-Xclang] wrappers), but only when the path names CMake's
    [cmake_pch.hxx] or [cmake_pch.hxx.pch]. A user PCH flag is preserved, and so
    is the explicit [-include] of the prelude header. *)

val rewrite_database : string -> string
(** Rewrite a [compile_commands.json] with {!strip_pch_flags} applied to every
    entry's ["command"] or ["arguments"], so clang-tidy never chases a PCH file
    that has not been built. Every other field and argument is preserved. *)

val system_includes : string -> string list
(** The absolute, non-framework directories from [compiler -v]. *)

val merge : (string * string list) list -> (string * string) list
(** [merge [(directory, files); ...]] pairs every file with the directory of the
    database it came from, dropping a file that already appeared under an
    absolute-normalised path in an earlier database. The first database in the
    list wins a duplicate, so the order is the order the databases were
    requested. *)

val command : string list -> int
(** [tidy [--compile-commands <path>]... [--jobs N] [--verbose]]. The flag
    repeats and the databases are linted as one deduplicated set of units; with
    no flag the single [build/debug/compile_commands.json] is used. A database
    that is absent contributes nothing, and if every requested database is
    absent the gate SKIPs. Each unit is linted with [-p] set to its own database
    directory. A diagnostic whose file sits under a directory the unit marks
    [-isystem] is third-party code and does not fail the unit, even when a macro
    expansion makes clang-tidy report it inside that header. Units run in a
    bounded pool of at most [N] children (default: the hardware thread count),
    each with its own captured pipe; the findings are still printed in database
    order, so the output does not depend on completion order. *)
