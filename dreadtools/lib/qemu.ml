let isa_debug_exit = "isa-debug-exit,iobase=0xf4,iosize=0x04"
let serial_tail_lines = 40
let trace_timeout_s = 30.0

type marker_check = { m_expects : string list; m_forbids : string list }

type boot = {
  iso : string;
  serial : string;
  expects : string list;
  forbids : string list;
  exit_code : int option;
  smp : int;
  mem : string;
  icount : bool;
  kvm : bool;
  trace : bool;
  timeout_s : float;
  extra : string list;
}

let default =
  {
    iso = "";
    serial = "build/serial.log";
    expects = [];
    forbids = [];
    exit_code = Some 0;
    smp = 4;
    mem = "2G";
    icount = false;
    kvm = false;
    trace = false;
    timeout_s = 180.0;
    extra = [];
  }

let stdout_log boot = boot.serial ^ ".stdout.log"
let trace_log boot = boot.serial ^ ".qemu.log"

let markers boot : marker_check =
  { m_expects = boot.expects; m_forbids = boot.forbids }

(* C++ [static_cast<int>] on a [long long]: the low 32 bits, interpreted as a
   signed value. OCaml's [int] is wider, so a flag or config value past
   [INT_MAX] must be truncated here rather than silently kept. *)
let truncate_int64 value = Int32.to_int (Int64.to_int32 value)
let truncate_int value = truncate_int64 (Int64.of_int value)

let read_descriptor descriptor =
  let buffer = Buffer.create 256 in
  let chunk = Bytes.create 256 in
  let rec loop () =
    match Unix.read descriptor chunk 0 (Bytes.length chunk) with
    | 0 -> ()
    | count ->
        Buffer.add_subbytes buffer chunk 0 count;
        loop ()
    | exception Unix.Unix_error (Unix.EINTR, _, _) -> loop ()
  in
  loop ();
  Buffer.contents buffer

let rec wait_for pid =
  match Unix.waitpid [] pid with
  | _, status -> status
  | exception Unix.Unix_error (Unix.EINTR, _, _) -> wait_for pid

(* [timeout] uses 124, 126 and 127 as exit codes, so a genuine exit code in
   100..127 is indistinguishable from a signal death and is read as one. The
   conversion itself is {!Proc.decode_wait_status}, the harness's only signal
   decoder; this module keeps its own spawn so it can redirect the serial log.
   Everything else (working directory, pinned locale, /dev/null stdin, log
   redirect, child-error pipe) matches {!Proc.run_redirected}. *)
let diagnostic_status = Proc.decode_wait_status

let child_environment () =
  let keep =
    Array.to_list (Unix.environment ())
    |> List.filter (fun entry ->
        (not (String.starts_with ~prefix:"LC_ALL=" entry))
        && not (String.starts_with ~prefix:"LANG=" entry))
  in
  Array.of_list (keep @ [ "LC_ALL=C"; "LANG=C" ])

let write_and_die descriptor message =
  (try
     ignore (Unix.write_substring descriptor message 0 (String.length message))
   with Unix.Unix_error _ -> ());
  Unix._exit 127

let spawn child =
  let error_read, error_write = Unix.pipe () in
  Unix.set_close_on_exec error_write;
  match Unix.fork () with
  | 0 ->
      Unix.close error_read;
      (try
         (try Unix.chdir (Tree.root ())
          with Unix.Unix_error (error, _, _) ->
            raise
              (Proc.Child_failure
                 ("cannot enter " ^ Tree.root () ^ ": "
                ^ Unix.error_message error)));
         child error_write
       with Proc.Child_failure message -> write_and_die error_write message);
      Unix._exit 127
  | pid ->
      Unix.close error_write;
      let message = read_descriptor error_read in
      Unix.close error_read;
      (pid, message)

let program_of command =
  match command with
  | program :: _ -> program
  | [] -> raise (Error.usage "empty command")

let run_redirected command log =
  let program = program_of command in
  let pid, message =
    spawn (fun _ ->
        let null = Unix.openfile "/dev/null" [ Unix.O_RDONLY ] 0 in
        Unix.dup2 null Unix.stdin;
        Unix.close null;
        let target =
          try
            Unix.openfile log
              [ Unix.O_WRONLY; Unix.O_CREAT; Unix.O_TRUNC ]
              0o644
          with Unix.Unix_error (error, _, _) ->
            raise
              (Proc.Child_failure
                 ("cannot redirect to " ^ log ^ ": " ^ Unix.error_message error))
        in
        Unix.dup2 target Unix.stdout;
        Unix.dup2 target Unix.stderr;
        Unix.close target;
        try Unix.execvpe program (Array.of_list command) (child_environment ())
        with Unix.Unix_error (error, _, _) ->
          raise
            (Proc.Child_failure
               ("cannot start " ^ program ^ ": " ^ Unix.error_message error)))
  in
  let status = diagnostic_status (wait_for pid) in
  if message <> "" then raise (Error.usage message);
  status

let run_inherited command =
  let program = program_of command in
  let pid, message =
    spawn (fun _ ->
        try Unix.execvpe program (Array.of_list command) (child_environment ())
        with Unix.Unix_error (error, _, _) ->
          raise
            (Proc.Child_failure
               ("cannot start " ^ program ^ ": " ^ Unix.error_message error)))
  in
  let status = diagnostic_status (wait_for pid) in
  if message <> "" then raise (Error.usage message);
  status

let decode_exit_status status =
  if status <= 0 || status mod 2 = 0 then None else Some ((status - 1) / 2)

let find_sub text needle from =
  let length = String.length text in
  let width = String.length needle in
  let rec walk index =
    if index + width > length then None
    else if String.sub text index width = needle then Some index
    else walk (index + 1)
  in
  walk from

let contains text needle = Option.is_some (find_sub text needle 0)

let check_markers text (markers : marker_check) =
  let problems = ref [] in
  let cursor = ref 0 in
  let continue = ref true in
  List.iter
    (fun marker ->
      if !continue then
        match find_sub text marker !cursor with
        | Some position -> cursor := position + String.length marker
        | None ->
            problems :=
              (if contains text marker then
                 "marker '" ^ marker ^ "' present but out of order"
               else "missing marker '" ^ marker ^ "'")
              :: !problems;
            continue := false)
    markers.m_expects;
  List.iter
    (fun marker ->
      if contains text marker then
        problems := ("forbidden marker '" ^ marker ^ "' present") :: !problems)
    markers.m_forbids;
  List.rev !problems

let split_lines text =
  let length = String.length text in
  let lines = ref [] in
  let start = ref 0 in
  while !start <= length do
    match String.index_from_opt text !start '\n' with
    | Some newline ->
        lines := String.sub text !start (newline - !start) :: !lines;
        start := newline + 1
    | None ->
        lines := String.sub text !start (length - !start) :: !lines;
        start := length + 1
  done;
  List.rev !lines

let tail text lines =
  let collected = split_lines text in
  let total = List.length collected in
  let drop = if total > lines then total - lines else 0 in
  let rec skip remaining values =
    match values with
    | _ :: rest when remaining > 0 -> skip (remaining - 1) rest
    | _ -> values
  in
  String.concat "\n" (skip drop collected)

let env_or name fallback =
  match Sys.getenv_opt name with Some value -> value | None -> fallback

let is_regular path =
  match Unix.stat path with
  | stat -> stat.Unix.st_kind = Unix.S_REG
  | exception Unix.Unix_error _ -> false

let read_whole channel =
  let buffer = Buffer.create 4096 in
  let chunk = Bytes.create 4096 in
  let rec loop () =
    match input channel chunk 0 (Bytes.length chunk) with
    | 0 -> ()
    | count ->
        Buffer.add_subbytes buffer chunk 0 count;
        loop ()
  in
  loop ();
  Buffer.contents buffer

(* The C++ [read_text] returns [""] for an unreadable file: the serial log is
   evidence, and a missing one is reported by the marker check instead. *)
let read_text path =
  match open_in_bin path with
  | channel ->
      Fun.protect
        ~finally:(fun () -> close_in_noerr channel)
        (fun () -> read_whole channel)
  | exception Sys_error _ -> ""

let read_config path =
  match open_in_bin path with
  | channel ->
      Fun.protect
        ~finally:(fun () -> close_in_noerr channel)
        (fun () -> read_whole channel)
  | exception Sys_error message ->
      raise
        (Error.Tool_error
           (Error.Usage, "internal error: " ^ path ^ ": " ^ message))

let config_failure message =
  Error.Tool_error (Error.Usage, "internal error: " ^ message)

(* yaml-cpp resolves a plain [`~`, `null`, `Null`, `NULL`] scalar, and an empty
   scalar, to a null node. A null node is not a scalar for [as<T>] and is not a
   map for [operator[]]: both answer "missing key" rather than throwing. *)
let null_scalar (scalar : Yaml.scalar) =
  match scalar.Yaml.tag with
  | Some "tag:yaml.org,2002:null" -> true
  | Some _ -> false
  | None ->
      scalar.Yaml.style = `Plain
      && List.mem scalar.Yaml.value [ ""; "~"; "null"; "Null"; "NULL" ]

let scalar_text node =
  match node with
  | `Scalar scalar ->
      if null_scalar scalar then None else Some scalar.Yaml.value
  | _ -> None

let is_digit character = character >= '0' && character <= '9'
let is_octal character = character >= '0' && character <= '7'

let is_hex character =
  is_digit character
  || (character >= 'a' && character <= 'f')
  || (character >= 'A' && character <= 'F')

let digit_value character =
  if is_digit character then Char.code character - Char.code '0'
  else if character >= 'a' && character <= 'f' then
    Char.code character - Char.code 'a' + 10
  else Char.code character - Char.code 'A' + 10

(* yaml-cpp's [convert<long long>] is a base-detecting [stoll]: an optional
   sign, then `0x` hex, a leading `0` octal, or decimal, and the whole scalar
   must be consumed. Leading zeroes are octal, `0b`/`0o`/underscores are not
   accepted, and the magnitude must fit in [long long]. *)
let yaml_integer text =
  let length = String.length text in
  if length = 0 then None
  else
    let sign, start =
      match text.[0] with '-' -> (-1, 1) | '+' -> (1, 1) | _ -> (1, 0)
    in
    if start >= length then None
    else
      let base, digits =
        if
          length - start >= 2
          && text.[start] = '0'
          && (text.[start + 1] = 'x' || text.[start + 1] = 'X')
        then (16, String.sub text (start + 2) (length - start - 2))
        else if text.[start] = '0' && length - start > 1 then
          (8, String.sub text (start + 1) (length - start - 1))
        else (10, String.sub text start (length - start))
      in
      let accepted =
        match base with 16 -> is_hex | 8 -> is_octal | _ -> is_digit
      in
      if digits = "" || not (String.for_all accepted digits) then None
      else
        let limit = if sign < 0 then Int64.min_int else Int64.max_int in
        let rec accumulate total index =
          if index = String.length digits then Some total
          else
            let digit = Int64.of_int (digit_value digits.[index]) in
            let bound =
              Int64.unsigned_div (Int64.sub limit digit) (Int64.of_int base)
            in
            if Int64.unsigned_compare total bound > 0 then None
            else
              accumulate
                (Int64.add (Int64.mul total (Int64.of_int base)) digit)
                (index + 1)
        in
        match accumulate 0L 0 with
        | None -> None
        | Some magnitude ->
            Some (if sign < 0 then Int64.neg magnitude else magnitude)

type config = { origin : string; root : Yaml.yaml option }

let lookup config dotted =
  let rec walk node segments =
    match segments with
    | [] -> None
    | key :: rest -> (
        match node with
        | `O { Yaml.m_members; _ } -> (
            let found =
              List.find_map
                (fun (name, value) ->
                  match scalar_text name with
                  | Some name when name = key -> Some value
                  | _ -> None)
                m_members
            in
            match found with
            | None -> None
            | Some child -> (
                match rest with [] -> scalar_text child | _ -> walk child rest))
        | `Scalar scalar ->
            if null_scalar scalar then None
            else
              raise
                (config_failure
                   (Printf.sprintf "%s: operator[] call on a scalar (key: %S)"
                      config.origin key))
        | `A _ | `Alias _ -> None)
  in
  match config.root with
  | Some (`O _ as root) -> walk root (String.split_on_char '.' dotted)
  | _ -> None

let config_string config key =
  match lookup config key with
  | Some value -> value
  | None ->
      raise (config_failure (config.origin ^ ": missing key '" ^ key ^ "'"))

let config_integer config key =
  match lookup config key with
  | None ->
      raise (config_failure (config.origin ^ ": missing key '" ^ key ^ "'"))
  | Some text -> (
      match yaml_integer text with
      | Some value -> value
      | None ->
          raise
            (config_failure
               (config.origin ^ ": '" ^ key ^ "' is not an integer: " ^ text)))

(* The config surface is dread.yaml's dotted scalars, as dread/yaml.hpp
   exposes it: a missing file or a missing key is an error that names the
   origin, and a null scalar counts as a missing key. ocaml-yaml (libyaml)
   does the parsing here where the C++ used yaml-cpp. The accepted syntax is
   the same for this file's shapes; the differences are in the messages:
   yaml-cpp reports "yaml-cpp: error at line L, column C: ...", while
   libyaml's message and the absent line/column are passed through, and a
   non-integer scalar names the text instead of saying "bad conversion".
   Anchors and aliases are not expanded by ocaml-yaml's [yaml] type but are by
   yaml-cpp; dread.yaml uses neither. *)

let config_cell =
  lazy
    (let path = Filename.concat (Tree.root ()) "dread.yaml" in
     let root =
       if is_regular path then
         match Yaml.yaml_of_string (read_config path) with
         | Ok root -> Some root
         | Error (`Msg message) ->
             raise (config_failure (path ^ ": " ^ message))
       else None
     in
     { origin = path; root })

let config () = Lazy.force config_cell

let qemu_binary () =
  (* The fallback is evaluated even when the variable is set, as the C++
     pass-by-value [env_or] does: a config error is not skipped by an
     environment override. *)
  let fallback = config_string (config ()) "qemu.binary" in
  env_or "DREAD_QEMU" fallback

let defaults () =
  let configuration = config () in
  let mem = config_string configuration "qemu.memory" in
  let smp = truncate_int64 (config_integer configuration "qemu.smp") in
  if smp < 1 then raise (Error.usage "qemu.smp must be positive");
  { default with mem; smp }

let with_timeout command seconds =
  let budget = Int64.to_string (Int64.of_float (ceil seconds)) in
  [ "timeout"; "-s"; "KILL"; budget ] @ command

let boot_argv boot =
  let pin = env_or "DREAD_TASKSET" "" in
  let prefix = if pin = "" then [] else [ "taskset"; "-c"; pin ] in
  let base =
    prefix
    @ [
        qemu_binary ();
        "-M";
        "q35";
        "-m";
        boot.mem;
        "-smp";
        string_of_int boot.smp;
        "-cdrom";
        boot.iso;
        "-boot";
        "d";
        "-display";
        "none";
        "-monitor";
        "none";
        "-serial";
        "file:" ^ boot.serial;
        "-no-reboot";
        "-device";
        isa_debug_exit;
      ]
  in
  let accelerated =
    if boot.icount then base @ [ "-icount"; "shift=0" ] else base
  in
  let accelerated =
    if boot.kvm then accelerated @ [ "-accel"; "kvm"; "-cpu"; "host" ]
    else accelerated
  in
  let with_extra = accelerated @ boot.extra in
  if boot.trace then
    with_extra @ [ "-d"; "int,cpu_reset"; "-D"; trace_log boot ]
  else with_extra

let interactive_argv ~iso ~smp ~mem =
  [
    qemu_binary ();
    "-M";
    "q35";
    "-m";
    mem;
    "-smp";
    string_of_int smp;
    "-cdrom";
    iso;
    "-boot";
    "d";
    "-display";
    "none";
    "-monitor";
    "none";
    "-serial";
    "stdio";
    "-no-reboot";
  ]

let remove path = try Sys.remove path with Sys_error _ -> ()

let rec create_directories path =
  if path <> "" && path <> "." && path <> "/" then
    begin if not (Sys.file_exists path) then begin
      create_directories (Filename.dirname path);
      try Unix.mkdir path 0o777 with Unix.Unix_error _ -> ()
    end
    end

(* A failure re-runs once with `-d int,cpu_reset`: the log is evidence, and it
   is best-effort because the primary failure is already known. *)
let trace_rerun boot =
  remove boot.serial;
  let traced = { boot with trace = true } in
  let budget = Float.min trace_timeout_s boot.timeout_s in
  ignore
    (run_redirected
       (with_timeout (boot_argv traced) budget)
       (stdout_log traced))

let execute boot =
  if not (is_regular boot.iso) then
    raise
      (Error.missing
         ("ISO not found: " ^ boot.iso ^ " (build it with `just iso`)"));
  create_directories (Filename.dirname boot.serial);
  remove boot.serial;
  remove (trace_log boot);
  remove (stdout_log boot);
  let status =
    run_redirected
      (with_timeout (boot_argv boot) boot.timeout_s)
      (stdout_log boot)
  in
  if status = 124 || status = 137 then begin
    trace_rerun boot;
    raise
      (Error.fail
         (Printf.sprintf "boot timed out after %.1fs: %s\nserial tail:\n%s"
            boot.timeout_s boot.iso
            (tail (read_text boot.serial) serial_tail_lines)))
  end;
  if status = 127 then
    raise
      (Error.missing
         (qemu_binary () ^ " is not in PATH (run inside the devshell)"));
  if status < 0 || status = 126 then
    raise (Error.usage ("cannot run " ^ qemu_binary ()));
  let serial = read_text boot.serial in
  let problems = check_markers serial (markers boot) in
  let problems =
    match boot.exit_code with
    | Some expected ->
        let decoded = decode_exit_status status in
        if decoded = Some expected then problems
        else
          problems
          @ [
              "isa-debug-exit code "
              ^ (match decoded with
                | Some code -> string_of_int code
                | None -> "none")
              ^ ", expected " ^ string_of_int expected ^ " (qemu status "
              ^ string_of_int status ^ ")";
            ]
    | None -> problems
  in
  if problems <> [] then begin
    trace_rerun boot;
    let message = Buffer.create 1024 in
    Buffer.add_string message ("boot failed: " ^ boot.iso);
    List.iter
      (fun problem ->
        Buffer.add_string message "\n  - ";
        Buffer.add_string message problem)
      problems;
    Buffer.add_string message "\nserial tail:\n";
    Buffer.add_string message (tail serial serial_tail_lines);
    Buffer.add_string message "\nqemu output tail:\n";
    Buffer.add_string message
      (tail (read_text (stdout_log boot)) serial_tail_lines);
    Buffer.add_string message ("\ntrace log: " ^ trace_log boot);
    raise (Error.fail (Buffer.contents message))
  end;
  Printf.printf "PASS  boot %-44s\n" boot.iso

let command argv =
  let parsed =
    Parsed.parse argv
      {
        Parsed.booleans =
          [ "icount"; "kvm"; "interactive"; "trace"; "any-exit" ];
        valued =
          [
            "iso";
            "serial";
            "expect";
            "forbid";
            "exit-code";
            "smp";
            "mem";
            "timeout";
            "extra";
          ];
      }
  in
  let iso = Parsed.required parsed "iso" in
  let defaults = defaults () in
  if Parsed.has parsed "interactive" then begin
    let smp = truncate_int (Parsed.int_value parsed "smp" defaults.smp) in
    let mem = Parsed.value parsed "mem" defaults.mem in
    let status = run_inherited (interactive_argv ~iso ~smp ~mem) in
    if status < 0 || status = 127 then
      raise
        (Error.missing
           (qemu_binary () ^ " is not in PATH (run inside the devshell)"));
    status
  end
  else begin
    let boot =
      {
        iso;
        serial = Parsed.value parsed "serial" "build/serial.log";
        smp = truncate_int (Parsed.int_value parsed "smp" defaults.smp);
        mem = Parsed.value parsed "mem" defaults.mem;
        icount = Parsed.has parsed "icount";
        kvm = Parsed.has parsed "kvm";
        trace = Parsed.has parsed "trace";
        timeout_s = Parsed.double_value parsed "timeout" 180.0;
        (* The else branch is not evaluated when --any-exit is present, so a
           junk --exit-code does not fail an --any-exit run. *)
        exit_code =
          (if Parsed.has parsed "any-exit" then None
           else Some (truncate_int (Parsed.int_value parsed "exit-code" 0)));
        expects = Parsed.values parsed "expect";
        forbids = Parsed.values parsed "forbid";
        extra = Parsed.values parsed "extra";
      }
    in
    execute boot;
    Error.to_int Error.Pass
  end
