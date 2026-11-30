(** Workflow lint, not a YAML validator: it catches a workflow calling a ./dread
    subcommand that does not exist, and a job that can hang because it has no
    timeout. *)

val problems : string -> string -> string list -> string list
(** [problems name text commands] returns every lint finding for one workflow
    document. The parser already removed comments and resolved structure, so a
    mention of ./dread elsewhere is not a subcommand call.

    ocaml-yaml keeps an alias as its anchor name and does not expand it, while
    yaml-cpp does. An alias anywhere in the document is reported as unsupported
    rather than silently misread. A non-scalar job key is reported as a lint
    problem; the C++ binary throws on such a key and exits 2 with "internal
    error", which this intentionally does not reproduce. [%YAML] directives
    parsed identically under libyaml and yaml-cpp for versions 1.1 and 1.2, so
    they need no special case. *)

val command : string list -> int
(** Lints [.forgejo/workflows/*.yml|yaml] against {!Subs.subcommands}; [78] when
    the directory has no workflow files, [1] when any problem is found. *)
