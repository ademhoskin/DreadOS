(** Bootgen: the deterministic generator for Limine boot plumbing and boot
    artifacts. One command, several emitters, one typed table per emitter.

    Determinism contract: for a fixed table the rendered bytes never change. No
    timestamps, no absolute paths, no locale or environment input, fixed
    ordering, LF line endings and exactly one trailing newline. [render] is a
    pure function of its table, so the same input always gives byte-identical
    output.

    The [command] contract: [--write] renders every emitter and writes its
    committed output, [--check] (the default) renders and compares, listing
    every stale file, and fails with exit 1 if any differ, exit 78 if an output
    cannot be read, exit 2 for usage. No output is written at build time; the
    committed files are the artifact and [--check] is the gate. *)

type request = {
  identifier : string;
      (** The kernel-side symbol, [snake_case], e.g. ["cmdline"]. *)
  request_type : string;
      (** The request struct, e.g. ["limine_executable_cmdline_request"]. *)
  request_id_macro : string;
      (** The request-id macro from <limine.h>, e.g.
          ["LIMINE_EXECUTABLE_CMDLINE_REQUEST_ID"]. *)
  response_type : string;
      (** The response struct, e.g. ["limine_executable_cmdline_response"]. *)
  accessor : string;  (** The generated accessor name, e.g. ["cmdline"]. *)
  accessor_return : string;
      (** The accessor's declared return type, e.g. ["char const*"]. *)
  required : bool;
      (** When true, the accessor traps if Limine supplied no response;
          otherwise it returns a null equivalent. *)
}
(** One Limine request row: the kernel-visible identifier, the request and
    response struct types from <limine.h>, the request-id macro, and whether a
    missing response is a boot failure. *)

val requests : request list
(** The Limine request table, seeded from main.cpp and <limine.h>. Stack size is
    not a request and is absent by design. *)

val render_requests_hpp : unit -> string
(** The text of dreados/kernel/gen/limine_requests.hpp. *)

val render_requests_cpp : unit -> string
(** The text of dreados/kernel/gen/limine_requests.cpp. *)

type section = {
  name : string;  (** Output section name, e.g. [".text"]. *)
  phdr : string;  (** The program header it binds to, e.g. ["text"]. *)
  alignment : string;  (** The [ALIGN] literal, e.g. ["0x1000"]. *)
  input : string list;
      (** The input patterns in order, e.g. [["KEEP(*(.text.start))"]]. *)
}
(** One linker-script section row, in image order. *)

val sections : section list
(** The kernel image layout table, matching the current dreados/kernel/linker.ld
    line for line. *)

val entry_symbol : string
(** The image entry point, ["_start"]. *)

val image_base : string
(** The link address, ["0xffffffff80000000"]. *)

val assertions : (string * string) list
(** The [ASSERT] pairs in script order: expression, message. *)

val render_linker_ld : unit -> string
(** The text of dreados/kernel/gen/linker.ld. *)

type conf_line = {
  key : string;  (** The option name, or ["/Name"] for a menu entry. *)
  value : string;  (** The value; empty for a menu entry line. *)
  indent : bool;  (** True when the line belongs to the last menu entry. *)
}
(** One limine.conf row: a top-level [key: value] or a menu entry line. *)

val conf_lines : conf_line list
(** The limine.conf table, matching what dreados/tools/mkiso.sh writes apart
    from the command line, which stays a mkiso.sh flag. *)

val render_limine_conf : unit -> string
(** The text of dreados/kernel/gen/limine.conf. *)

type emitter = {
  name : string;
      (** The emitter name used in reports, e.g. ["limine_requests.hpp"]. *)
  relative_path : string;
      (** The committed output path from the repository root. *)
  render : unit -> string;  (** The deterministic renderer. *)
}

val emitters : emitter list
(** Every emitter, in the order [command] processes them. *)

val banner : string -> string
(** The first line of every generated file: a one-line provenance banner for the
    given relative path. *)

val write : unit -> unit
(** Render every emitter and overwrite its committed output. Creates directories
    as needed. Raises [Error.Tool_error] with {!Error.Missing} when the
    repository root cannot be resolved and {!Error.Fail} when a write fails. *)

val stale : unit -> string list
(** Render every emitter and compare with the committed bytes, returning the
    relative paths that differ or are missing, in emitter order. Raises
    [Error.Tool_error] with {!Error.Missing} when a committed file cannot be
    read. *)

val command : string list -> int
(** [bootgen [--write] [--check]]: [--write] regenerates and reports, the
    default [--check] verifies and names every stale file. *)
