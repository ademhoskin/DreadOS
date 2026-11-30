(* Umbrella: the deterministic generator for the tidy umbrella translation
   units. One command, two emitters, one committed body.

   Determinism contract: for a fixed body the rendered bytes never change. No
   timestamps, no absolute paths, no environment input, LF line endings and
   exactly one trailing newline. The committed files are the artifact and
   [--check] is the gate, in the same spirit as bootgen. *)

type emitter = {
  name : string;
      (** The emitter name used in reports, e.g. ["umbrella_host.cpp"]. *)
  relative_path : string;
      (** The committed output path from the repository root, e.g.
          ["dreados/tests/umbrella/umbrella_host.cpp"]. *)
  render : unit -> string;  (** The deterministic renderer. *)
}

val emitters : emitter list
(** Every emitter, in the order [command] processes them: the host-flag TU and
    the kernel-flag TU. Both carry the same body, so one build preset's database
    and the other's lint the same header set under their own flags. *)

val banner : string -> string
(** The first line of every generated file: a one-line provenance banner for the
    given relative path. *)

val write : unit -> unit
(** Render every emitter and overwrite its committed output. Creates directories
    as needed. Raises [Error.Tool_error] with {!Error.Fail} when a write fails.
*)

val stale : unit -> string list
(** Render every emitter and compare with the committed bytes, returning the
    relative paths that differ or are missing, in emitter order. Raises
    [Error.Tool_error] with {!Error.Missing} when a committed file cannot be
    read. *)

val command : string list -> int
(** [tidy-umbrella [--write] [--check]]: [--write] regenerates and reports, the
    default [--check] verifies and names every stale file. *)
