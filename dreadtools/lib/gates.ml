type state = Pass | Fail | Skip | Pending

let to_string = function
  | Pass -> "PASS"
  | Fail -> "FAIL"
  | Skip -> "SKIP"
  | Pending -> "PENDING"

let parse_state = function
  | "PASS" -> Some Pass
  | "FAIL" -> Some Fail
  | "SKIP" -> Some Skip
  | "PENDING" -> Some Pending
  | _ -> None

type presence = { ready : bool; why : string }
type entry = { name : string; state : state; detail : string }
type tier = { label : string; claim : string; probe : unit -> presence }

type record = {
  outcome : state;
  seconds : float;
  utc : string;
  note : string;
  command : string list;
}

let found present = { ready = present; why = "" }
let absent detail = { ready = false; why = detail }
let join parts separator = String.concat separator parts

(* A closed stdout makes [isatty] fail, which the C++ [std::cout] treats as
   "not a terminal", and the line-buffered flush is best-effort there, as a
   C++ stream flush failure at exit does not change the exit code. [stderr] is
   flushed unguarded instead: a C++ [std::print] that cannot write throws and
   reaches the [Usage] handler, so an OCaml [Sys_error] must do the same. *)
let stdout_is_terminal () =
  try Unix.isatty Unix.stdout with Unix.Unix_error _ -> false

let flush_stdout_quietly () = try flush stdout with Sys_error _ -> ()

let is_regular path =
  match Unix.stat path with
  | stat -> stat.Unix.st_kind = Unix.S_REG
  | exception Unix.Unix_error _ -> false

let limine_assets =
  [ "limine"; "limine-bios.sys"; "limine-bios-cd.bin"; "limine-uefi-cd.bin" ]

let can_build_iso () =
  if not (Tree.has_file "dreados/kernel/linker.ld") then
    absent "dreados/kernel/linker.ld is not in the tree (kernel not started)"
  else if not (Tree.under "dreados/kernel" [ ".cpp"; ".cc"; ".S" ]) then
    absent "no kernel sources under dreados/kernel (M0 not started)"
  else if not (Tree.has_file "dreados/tools/mkiso.sh") then
    absent "dreados/tools/mkiso.sh is not in the tree"
  else
    let missing =
      List.filter
        (fun asset -> not (Tree.has_file ("external/limine/" ^ asset)))
        limine_assets
    in
    if missing <> [] then
      absent ("external/limine is missing " ^ join missing ", ")
    else if not (Proc.on_path "xorriso") then
      absent "xorriso is not in PATH (run inside the devshell)"
    else found true

let uapi_present () =
  let iso = can_build_iso () in
  if not iso.ready then absent ("blocked on M5 (datapath): " ^ iso.why)
  else
    let forwarder =
      Tree.under "dreados/user/netfwd" [ ".cpp"; ".cc" ]
      || Tree.has_file "dreados/user/netfwd.cpp"
    in
    if not forwarder then
      absent
        "dreados/user/netfwd is not in the tree (blocked on M8: uapi rings)"
    else found true

let kvm_present () =
  let iso = can_build_iso () in
  if not iso.ready then iso
  else if not (Sys.file_exists "/dev/kvm") then
    absent "/dev/kvm is absent (the KVM lane is nightly-only and advisory)"
  else found true

let host_present () =
  let present =
    Tree.under "dreados/tests/host" [ ".cpp" ]
    || Tree.under "dreados/kernel/mm" [ ".cpp"; ".cc" ]
    || Tree.under "dreados/kernel/net" [ ".cpp"; ".cc" ]
    || Tree.under "dreados/kernel/sched" [ ".cpp"; ".cc" ]
    || Tree.under "dreados/kernel/sys" [ ".cpp"; ".cc" ]
    || Tree.under "dreados/kernel/lib" [ ".cpp"; ".cc" ]
  in
  if not present then
    absent "no host-testable kernel code or dreados/tests/host sources yet"
  else found true

let kernel_present () =
  if not (Tree.has_file "dreados/kernel/linker.ld") then
    absent "dreados/kernel/linker.ld is not in the tree"
  else if not (Tree.under "dreados/kernel" [ ".cpp"; ".cc"; ".S" ]) then
    absent "no kernel sources under dreados/kernel"
  else found true

let harness_present () =
  if
    (not (Tree.under "dreadtools/tests" [ ".cpp" ]))
    && (not (Tree.under "dreadtools/src" [ ".cpp" ]))
    && (not (Tree.under "dreadtools/lib" [ ".ml"; ".mli" ]))
    && not (Tree.under "dreadtools/bin" [ ".ml"; ".mli" ])
  then absent "dreadtools has no harness sources"
  else found true

let tiers () =
  [
    {
      label = "harness";
      claim =
        "the harness itself decodes exit codes, orders markers and parses \
         budgets correctly";
      probe = harness_present;
    };
    {
      label = "budgets";
      claim = "every budget is a recorded number with a unit, not an adjective";
      probe = (fun () -> found (Tree.under "dreados/tests/budgets" [ ".txt" ]));
    };
    {
      label = "host";
      claim =
        "arch-free logic under dreados/kernel/{mm,net,sched,sys,lib} passes \
         native tests";
      probe = host_present;
    };
    {
      label = "kernel";
      claim =
        "every TU compiles with the kernel flag set; nm -u empty; no ctors";
      probe = kernel_present;
    };
    {
      label = "qemu";
      claim =
        "boot matrix {debug,release} x {smoke,faults,sched,pci,net} passes";
      probe = can_build_iso;
    };
    {
      label = "shape";
      claim =
        "forwarding shape under -icount: 0 allocs, 0 copies, bounded doorbells";
      probe = can_build_iso;
    };
    {
      label = "uapi";
      claim =
        "userspace -> NIC: 0 syscalls/packet, 0 copies, 0 allocs, bounded \
         doorbells";
      probe = uapi_present;
    };
    {
      label = "kvm";
      claim =
        "wall-clock throughput and wakeup latency on a pinned vCPU (advisory)";
      probe = kvm_present;
    };
    {
      label = "dreadstd";
      claim =
        "the vendored dreadstd library passes its own gate and still links";
      probe = (fun () -> found (Tree.has_file "dreadstd/justfile"));
    };
  ]

let probe tier = tier.probe ()

let tier_named name =
  match List.find_opt (fun tier -> tier.label = name) (tiers ()) with
  | Some tier -> tier
  | None ->
      let known = List.map (fun tier -> tier.label) (tiers ()) in
      raise
        (Error.usage ("unknown tier " ^ name ^ "; known: " ^ join known ", "))

let status_failed entries strict =
  List.exists
    (fun entry -> entry.state = Fail || (strict && entry.state <> Pass))
    entries

let read_text path =
  let channel = open_in_bin path in
  let buffer = Buffer.create 4096 in
  let chunk = Bytes.create 4096 in
  let rec loop () =
    match input channel chunk 0 (Bytes.length chunk) with
    | 0 -> ()
    | count ->
        Buffer.add_subbytes buffer chunk 0 count;
        loop ()
  in
  Fun.protect
    ~finally:(fun () -> close_in_noerr channel)
    (fun () ->
      loop ();
      Buffer.contents buffer)

let parse_state_text text =
  let length = String.length text in
  let rec walk start values =
    if start > length then values
    else
      let newline =
        match String.index_from_opt text start '\n' with
        | Some position -> position
        | None -> length
      in
      let line = String.sub text start (newline - start) in
      let values =
        match String.index_opt line '=' with
        | Some equals when equals > 0 ->
            let key = String.sub line 0 equals in
            if List.mem_assoc key values then values
            else
              values
              @ [
                  ( key,
                    String.sub line (equals + 1)
                      (String.length line - equals - 1) );
                ]
        | _ -> values
      in
      if newline = length then values else walk (newline + 1) values
  in
  walk 0 []

let state_path tier =
  Filename.concat
    (Filename.concat (Filename.concat (Tree.root ()) "build") "gates")
    (tier ^ ".status")

let effective tier =
  let presence = probe tier in
  if not presence.ready then
    { name = tier.label; state = Skip; detail = presence.why }
  else
    let file = state_path tier.label in
    if not (is_regular file) then
      {
        name = tier.label;
        state = Pending;
        detail = "not run in this checkout";
      }
    else
      let values =
        match read_text file with
        | text -> parse_state_text text
        | exception Sys_error _ -> []
      in
      match List.assoc_opt "status" values with
      | Some status -> (
          match parse_state status with
          | Some state ->
              {
                name = tier.label;
                state;
                detail =
                  Option.value (List.assoc_opt "detail" values) ~default:"";
              }
          | None ->
              {
                name = tier.label;
                state = Pending;
                detail = "recorded state is unreadable";
              })
      | None ->
          {
            name = tier.label;
            state = Pending;
            detail = "recorded state is unreadable";
          }

let one_line text =
  let buffer = Buffer.create (String.length text) in
  String.iter
    (fun character ->
      if character = '\n' then Buffer.add_string buffer "\\n"
      else if character <> '\r' then Buffer.add_char buffer character)
    text;
  Buffer.contents buffer

let format_seconds seconds = Printf.sprintf "%.3f" seconds

let render_state record =
  let text = Buffer.create 128 in
  Buffer.add_string text "status=";
  Buffer.add_string text (to_string record.outcome);
  Buffer.add_string text "\nseconds=";
  Buffer.add_string text (format_seconds record.seconds);
  Buffer.add_string text "\nutc=";
  Buffer.add_string text record.utc;
  Buffer.add_string text "\ndetail=";
  Buffer.add_string text (one_line record.note);
  Buffer.add_string text "\ncommand=";
  Buffer.add_string text (String.concat " " (List.map one_line record.command));
  Buffer.add_char text '\n';
  Buffer.contents text

let utc_now () =
  let parts = Unix.gmtime (Unix.time ()) in
  Printf.sprintf "%04d-%02d-%02dT%02d:%02d:%02dZ"
    (parts.Unix.tm_year + 1900)
    (parts.Unix.tm_mon + 1) parts.Unix.tm_mday parts.Unix.tm_hour
    parts.Unix.tm_min parts.Unix.tm_sec

let is_directory path =
  match Unix.stat path with
  | stat -> stat.Unix.st_kind = Unix.S_DIR
  | exception Unix.Unix_error _ -> false

let create_directories directory =
  let failure error =
    raise
      (Error.usage
         ("cannot create " ^ directory ^ ": " ^ Unix.error_message error))
  in
  let rec make path =
    if path = "" || path = "." || path = Filename.dirname path then ()
    else if is_directory path then ()
    else begin
      make (Filename.dirname path);
      match Unix.mkdir path 0o755 with
      | () -> ()
      | exception Unix.Unix_error (Unix.EEXIST, _, _) -> ()
      | exception Unix.Unix_error (error, _, _) -> failure error
    end
  in
  try make directory with Unix.Unix_error (error, _, _) -> failure error

let record tier state detail command seconds =
  let file = state_path tier in
  create_directories (Filename.dirname file);
  let channel =
    try open_out_bin file
    with Sys_error _ ->
      raise (Error.usage ("cannot record gate state for " ^ tier))
  in
  Fun.protect
    ~finally:(fun () -> close_out_noerr channel)
    (fun () ->
      output_string channel
        (render_state
           {
             outcome = state;
             seconds;
             utc = utc_now ();
             note = detail;
             command;
           }))

let started () = Unix.gettimeofday ()
let seconds_since start = Unix.gettimeofday () -. start

let status_command argv =
  let parsed =
    Parsed.parse argv
      { Parsed.booleans = [ "markdown"; "strict" ]; valued = [] }
  in
  let strict = Parsed.has parsed "strict" in
  let markdown = Parsed.has parsed "markdown" in
  let tiers = tiers () in
  let entries = List.map effective tiers in
  let width =
    List.fold_left
      (fun width tier -> max width (String.length tier.label))
      0 tiers
  in
  if markdown then begin
    print_endline "| tier | state | proves | detail |";
    print_endline "| --- | --- | --- | --- |";
    List.iter
      (fun entry ->
        let replaced = Buffer.create (String.length entry.detail) in
        String.iter
          (fun character ->
            if character = '|' then Buffer.add_string replaced "\\|"
            else Buffer.add_char replaced character)
          entry.detail;
        Printf.printf "| `%s` | %s | %s | %s |\n" entry.name
          (to_string entry.state) (tier_named entry.name).claim
          (Buffer.contents replaced))
      entries
  end
  else
    List.iter
      (fun entry ->
        Printf.printf "%-*s  %-7s  %s\n" width entry.name
          (to_string entry.state) (tier_named entry.name).claim;
        if entry.state <> Pass then
          Printf.printf "%-*s  %-7s  %s\n" width "" "" entry.detail)
      entries;
  let failed = status_failed entries strict in
  if strict && failed then begin
    Printf.eprintf
      "\nstrict: at least one tier proved nothing (SKIP/PENDING/FAIL)\n";
    flush stderr
  end;
  Error.to_int (if failed then Error.Fail else Error.Pass)

let require_command argv =
  let parsed = Parsed.parse argv { Parsed.booleans = []; valued = [] } in
  match Parsed.positionals parsed with
  | [] -> raise (Error.usage "gates require needs a tier")
  | name :: _ ->
      let entry = effective (tier_named name) in
      Printf.printf "REQUIRE  %s: %s (%s)\n" name (to_string entry.state)
        entry.detail;
      Error.to_int (if entry.state = Pass then Error.Pass else Error.Fail)

let command_after_tier parsed =
  let positionals = Parsed.positionals parsed in
  let after = match positionals with _ :: rest -> rest | [] -> [] in
  after @ Parsed.remainder parsed

let run_command argv =
  let parsed =
    Parsed.parse argv { Parsed.booleans = [ "strict" ]; valued = [] }
  in
  match Parsed.positionals parsed with
  | [] -> raise (Error.usage "gates run needs a tier")
  | name :: _ ->
      let tier = tier_named name in
      let command = command_after_tier parsed in
      if command = [] then
        raise (Error.usage "gates run needs a command after the tier");
      let start = started () in
      let presence = probe tier in
      if not presence.ready then
        if Parsed.has parsed "strict" then begin
          record name Fail presence.why command (seconds_since start);
          Printf.eprintf "FAIL  %s: %s (strict)\n" name presence.why;
          flush stderr;
          Error.to_int Error.Fail
        end
        else begin
          record name Skip presence.why command (seconds_since start);
          Printf.printf "SKIP  %s: %s\n" name presence.why;
          Error.to_int Error.Pass
        end
      else begin
        Printf.printf "RUN   %s: %s\n" name (join command " ");
        (* The C++ [std::cout] is line-buffered on a terminal and block-buffered
           when redirected, so [RUN] reaches a pty before the child and a
           redirected file after it. OCaml's [stdout] is never line-buffered,
           so the terminal case needs an explicit flush here; the redirected
           case stays buffered and is flushed at exit, as the C++ does. *)
        if stdout_is_terminal () then flush_stdout_quietly ();
        let status = Proc.run_inherited command in
        let seconds = seconds_since start in
        if status = 0 then begin
          record name Pass "gate passed" command seconds;
          Printf.printf "PASS  %s (%.1fs)\n" name seconds;
          Error.to_int Error.Pass
        end
        else begin
          let detail =
            if status < 0 then "cannot run " ^ List.hd command
            else "exit status " ^ string_of_int status
          in
          record name Fail detail command seconds;
          Printf.eprintf "FAIL  %s: %s (%.1fs)\n" name detail seconds;
          (* C++ [stderr] is unbuffered, so the FAIL line is written before the
             buffered stdout RUN line at exit. OCaml's [stderr] is buffered and
             flushed after [stdout], so flush it here to match. *)
          flush stderr;
          Error.to_int (if status < 0 then Error.Usage else Error.Fail)
        end
      end

let command argv =
  match argv with
  | [] -> raise (Error.usage "gates needs `status`, `require` or `run`")
  | "status" :: rest -> status_command rest
  | "require" :: rest -> require_command rest
  | "run" :: rest -> run_command rest
  | subcommand :: _ ->
      raise (Error.usage ("gates: unknown subcommand " ^ subcommand))
