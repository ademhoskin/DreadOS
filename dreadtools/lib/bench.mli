(** The datapath, latency and throughput gates. Nothing on the packet path
    formats; the gate parses the one summary line off serial and compares it
    with the recorded budgets.

    The summary kind is the word after [`dread: `], so it is a variant rather
    than a string two call sites could swap. *)

type kind = Shape | Uapi | Latency

val to_string : kind -> string

type gate = {
  name : string;
  preset : string;
  cmdline : string;
  kind : kind;
  icount : bool;
  kvm : bool;
  uapi : bool;
}

val gate_for : string -> gate
(** Raises [Error.Tool_error] with {!Error.Usage} for an unknown gate, naming
    the four known ones. *)

val parse_integer : string -> int64 option
(** [std::from_chars] semantics for [long long]: optional minus, digits, whole
    string consumed. *)

val parse_summary : string -> kind -> ((string * string) list, string) result
(** The last [`dread: <kind> key=value ...`] line in the serial log, key order
    of first appearance and first duplicate winning. Errors when no such line
    exists. *)

val number : (string * string) list -> string -> (int64, string) result
(** A summary value as an integer; the message names the key and the text. *)

val datapath_problems :
  (string * string) list ->
  (string * int64) list ->
  bool ->
  (string list, string) result
(** [datapath_problems summary budgets uapi]. [uapi] adds the syscall-per-packet
    equality. A budget of [0] still compares for the equalities, as the C++
    struct's zero means "not recorded" only for the ceilings. *)

val latency_problems :
  (string * string) list ->
  (string * int64) list ->
  (string list, string) result

val throughput_problems : (string * string) list -> (string list, string) result
(** [pps] must be a number consumed in full. Leading white space is allowed,
    matching [std::stod]; the OCaml port accepts a few literals [stod] would not
    (underscore separators), which is recorded rather than widened silently for
    any other field. *)

val publish : string -> (string * string) list -> unit
(** Writes [build/bench/<gate>.md] and prints the same Markdown. Raises
    {!Error.Usage} when the row cannot be written. *)

val command : string list -> int
(** [bench --gate shape|uapi|latency|uapi-bench [--iso <path>] [--serial <path>]
     [--timeout S]]. *)
