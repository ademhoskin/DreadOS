(** The workflow subcommands: the sequences `./dread <sub>` runs, and the
    subcommand list the workflows linter validates CI against. *)

val subcommands : string list
(** Every accepted workflow subcommand name, for dispatch and for lint. *)

val command : string list -> int
(** [command argv] runs the subcommand [argv] names and returns its exit code.
    An unknown subcommand, an unknown tier or bench name, or a wrong argument
    count is usage (2). Children run in the repository root, per [Proc]; the
    exit-code contract is [0]/[1]/[2]/[78]. *)
