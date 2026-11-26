(** One QEMU boot: the ISO, the serial log, and what the boot must prove.

    The boot passes on three independent facts: the isa-debug-exit status, the
    ordered serial markers, and that the guest finished inside its budget. A
    failure re-runs once with interrupt tracing so the uploaded log names the
    fault. *)

val isa_debug_exit : string
(** The QEMU device whose guest write becomes the process status. *)

val serial_tail_lines : int
(** How many lines of serial and QEMU output a failure quotes. *)

val trace_timeout_s : float
(** The trace re-run's cap; the effective budget is [min] of this and the boot
    timeout. *)

type marker_check = { m_expects : string list; m_forbids : string list }
(** Markers a boot must print in order, and ones it must never print. *)

type boot = {
  iso : string;
  serial : string;
  expects : string list;
  forbids : string list;
  exit_code : int option;  (** [None] is [--any-exit]. *)
  smp : int;
  mem : string;
  icount : bool;
  kvm : bool;
  trace : bool;
  timeout_s : float;
  extra : string list;
}

val default : boot
(** The C++ [Boot] member-initialised defaults, without consulting dread.yaml.
    [bench] starts from these, not from {!defaults}. *)

val stdout_log : boot -> string
(** [serial ^ ".stdout.log"]. *)

val trace_log : boot -> string
(** [serial ^ ".qemu.log"]. *)

val markers : boot -> marker_check

val decode_exit_status : int -> int option
(** QEMU exits with [(code << 1) | 1]. [None] for a non-positive or even status:
    that is not a test result, and the caller reports it as [none]. *)

val check_markers : string -> marker_check -> string list
(** Each expected marker is searched from just after the previous hit, so a
    marker that is present before its predecessor is reported as "present but
    out of order" rather than "missing". Forbids are membership tests appended
    in order after the first expect failure. *)

val tail : string -> int -> string
(** The last [n] newline-separated lines, joined with ['\n'] and with no added
    trailing newline. A trailing newline in the input yields a final empty line,
    matching the C++ line walk. *)

val boot_argv : boot -> string list
(** The QEMU invocation, including the optional [DREAD_TASKSET] pin. *)

val interactive_argv : iso:string -> smp:int -> mem:string -> string list

val defaults : unit -> boot
(** Reads [qemu.memory] and [qemu.smp] from dread.yaml, with [DREAD_QEMU]
    overriding [qemu.binary]. A config error is reported through the same
    ["internal error:"] shape the C++ [std::exception] handler uses.

    The YAML surface is the dotted-scalar subset [dread/yaml.hpp] exposes. The
    parser is ocaml-yaml rather than yaml-cpp, so a syntax or conversion error
    carries libyaml's wording and no line/column; a missing key and a null
    scalar produce the C++ message exactly. Anchors and aliases are not
    expanded. The repo's dread.yaml uses none of the divergent shapes. *)

val execute : boot -> unit
(** Runs the boot and raises [Error.Tool_error] on a timeout, a missing QEMU, a
    missing ISO, ordered-marker failure or an exit-status mismatch.

    This carries its own child runner so it can redirect the serial log, but it
    decodes the status with {!Proc.decode_wait_status}, the harness's only
    signal decoder. As in the C++, a genuine exit code in 100..127 is
    indistinguishable from a signal death, and [timeout] itself uses 124, 126
    and 127; such a status is read as the corresponding signal. Working
    directory, locale, stdin and log redirect match [Proc]. *)

val command : string list -> int
(** [qemu --iso <path> ...]. *)
