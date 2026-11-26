(** The gate table: presence from the filesystem, outcome from a recorded state
    file.

    A tier is never green by accident: [Skip] means the subject is not on disk,
    [Pending] means it is but the gate did not run in this checkout. *)

type state = Pass | Fail | Skip | Pending

val to_string : state -> string
val parse_state : string -> state option

type presence = { ready : bool; why : string }
type entry = { name : string; state : state; detail : string }
type tier = { label : string; claim : string; probe : unit -> presence }

val tiers : unit -> tier list
val probe : tier -> presence
val effective : tier -> entry

val status_failed : entry list -> bool -> bool
(** [status_failed entries strict] is true when any entry is [Fail], or any is
    not [Pass] and [strict] is set. *)

type record = {
  outcome : state;
  seconds : float;
      (** Wall-clock elapsed time from [Unix.gettimeofday]; the C++ harness uses
          [std::chrono::steady_clock], so a system clock step can make the
          recorded number differ. *)
  utc : string;
  note : string;
  command : string list;
}

val render_state : record -> string
(** [build/gates/<tier>.status]: key=value lines, one write, no rewriting. *)

val parse_state_text : string -> (string * string) list
val state_path : string -> string
val utc_now : unit -> string

val record : string -> state -> string -> string list -> float -> unit
(** [record tier state detail command seconds] writes the state file, creating
    [build/gates] when needed with mode [0o755] subject to the process umask,
    where the C++ [create_directories] uses its default mode. The recorded file
    content is unaffected; only the directory permission bits can differ under a
    non-default umask. *)

val command : string list -> int
(** [gates status|require|run]; the exit code is the command's contract. [run]
    reproduces the C++ stream buffering: [RUN] goes to [stdout] and is flushed
    before spawning only when [stdout] is a terminal, because the C++
    [std::cout] is line-buffered there; when redirected it stays buffered, so a
    child writing to the same file appears before [RUN]. [FAIL] goes to [stderr]
    and is flushed immediately, matching the unbuffered C++ [stderr]. *)
