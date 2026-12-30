(** The `using` and initialization conventions for the hand-written C++
    translation units.

    The rules are enforced over every [.cpp] and [.hpp] under [dreadstd/] and
    [dreados/], with [external/], [third_party/] and build output skipped:

    - a qualified [dreadstd::], [dread::] or [dreados::] name may not appear at
      a use site;
    - [using namespace] is not allowed;
    - a [.cpp] may not re-declare a name the prelude already exposes with a
      fully qualified [dreadstd::] [using] declaration (a leading `::` is
      accepted); alias-qualified spellings are not resolved;
    - every named using declaration sits at the narrowest scope that encloses
      all of its uses, at the top of that scope, and each block is sorted
      case-insensitively by the name it imports;
    - a variable declaration is brace-initialized: [T x = v;] is flagged,
      whatever the storage class, whether it is a default member initializer, a
      condition or for-init declaration or a structured binding;
    - [static_cast<T>(literal)] with an integer-literal operand and one of the
      integer aliases ([u8] to [u64], [usize], [i8] to [i64], [isize]) as the
      target is flagged: the literal carries its type, so [T{...}] does the same
      conversion and [narrow_cast] names a deliberate truncation.

    A class body is not a declaration scope for a using-declaration: at class
    scope the line would be a member using-declaration, which may only name a
    base-class member. A name used only in a class body is therefore declared in
    the class's enclosing scope.

    Comments, string and character literals and raw string literals are ignored,
    and an out-of-line member definition is not a use site. *)

type violation = { path : string; line : int; reason : string; header : bool }
(** One finding. [path] is relative to the root and [line] is one-based.
    [header] is [true] when the rule the finding belongs to also applies to
    headers: the brace-initialization rule, the reinterpret_cast allowlist rule
    and the literal-cast rule. The other rules apply to translation units only.
*)

val analyse : path:string -> text:string -> violation list
(** Scan one translation unit. [path] appears in the report and selects the
    reinterpret_cast allowlist. *)

val analyse_with_prelude :
  prelude:string list -> path:string -> text:string -> violation list
(** Like {!analyse}, with [prelude] as the list of names the prelude exposes; a
    [using] declaration of one of them in a [.cpp] is reported. *)

val prelude_names_of_text : string -> string list
(** The distinct names declared by [using] in a prelude header's text, sorted.
*)

val prelude_names : root:string -> string list
(** The names the prelude exposes at [root], read from
    [dreadstd/include/dreadstd/prelude.hpp]; empty when the file is absent. *)

val scan_root : root:string -> violation list
(** Scan every in-scope [.cpp] and [.hpp] below [root], in path then line order.
*)

val command_in : root:string -> string list -> int
(** [command_in ~root argv] parses [argv], scans [root] and prints either the
    violations or the PASS line. Returns the {!Error} exit code: [0] when clean,
    [1] when anything is reported, [2] for an unknown flag. *)

val command : string list -> int
(** The same command against {!Tree.root}. *)
