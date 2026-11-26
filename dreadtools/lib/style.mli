(** The `using` convention for the hand-written C++ translation units.

    Three rules are enforced over every [.cpp] under [dreadstd/] and [dreados/],
    with [external/] and build output skipped:

    - a qualified [dreadstd::] or [dread::] name may not appear at a use site;
    - [using namespace] is not allowed;
    - every named using declaration sits at the narrowest scope that encloses
      all of its uses, at the top of that scope, and each block is sorted
      case-insensitively by the name it imports.

    A class body is not a declaration scope for a using-declaration: at class
    scope the line would be a member using-declaration, which may only name a
    base-class member. A name used only in a class body is therefore declared in
    the class's enclosing scope.

    Comments, string and character literals and raw string literals are ignored,
    and an out-of-line member definition is not a use site. *)

type violation = { path : string; line : int; reason : string }
(** One finding. [path] is relative to the root and [line] is one-based. *)

val analyse : path:string -> text:string -> violation list
(** Scan one translation unit. The path is only used in the report. *)

val scan_root : root:string -> violation list
(** Scan every in-scope [.cpp] below [root], in path then line order. *)

val command_in : root:string -> string list -> int
(** [command_in ~root argv] parses [argv], scans [root] and prints either the
    violations or the PASS line. Returns the {!Error} exit code: [0] when clean,
    [1] when anything is reported, [2] for an unknown flag. *)

val command : string list -> int
(** The same command against {!Tree.root}. *)
