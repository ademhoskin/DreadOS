(** Flag parsing.

    Boolean flags never consume a value, valued flags always need one, and
    anything undeclared is a usage error rather than a flag parsed and ignored.
    [--] ends flag parsing; the tokens after it are the remainder, which is how
    [gates run <tier> -- <command...>] reaches the child untouched. *)

type spec = {
  booleans : string list;  (** Flags that never take a value. *)
  valued : string list;  (** Flags that always need one. *)
}

type t

val parse : string list -> spec -> t
(** Raises [Error.Tool_error] with {!Error.Usage} for an unknown flag, a boolean
    given a value, a valued flag with no value, or a malformed number. *)

val has : t -> string -> bool
(** True when the flag was seen at least once. *)

val value : t -> string -> string -> string
(** The last value of a flag, or the fallback when absent. *)

val required : t -> string -> string
(** The last value of a flag; raises {!Error.Usage} when absent. *)

val values : t -> string -> string list
(** Every value of a flag in the order given; [[]] when absent. *)

val int_value : t -> string -> int -> int
(** The flag as an integer, or the fallback. Raises {!Error.Usage} when the text
    is not a whole number. *)

val double_value : t -> string -> float -> float
(** The flag as a float, or the fallback. Raises {!Error.Usage} when the text is
    not a number. *)

val positionals : t -> string list
(** Non-flag tokens before [--], in order. *)

val remainder : t -> string list
(** Tokens after [--], untouched. *)
