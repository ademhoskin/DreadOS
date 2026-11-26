type kind = Shape | Uapi | Latency

let to_string = function
  | Shape -> "shape"
  | Uapi -> "uapi"
  | Latency -> "latency"

type gate = {
  name : string;
  preset : string;
  cmdline : string;
  kind : kind;
  icount : bool;
  kvm : bool;
  uapi : bool;
}

let mkiso = "dreados/tools/mkiso.sh"
let datapath_budget_path = "dreados/tests/budgets/datapath.txt"
let latency_budget_path = "dreados/tests/budgets/latency.txt"

let gate_for name =
  match name with
  | "shape" ->
      {
        name = "shape";
        preset = "shape";
        cmdline = "test=shape quiet=0";
        kind = Shape;
        icount = true;
        kvm = false;
        uapi = false;
      }
  | "uapi" ->
      {
        name = "uapi";
        preset = "shape";
        cmdline = "test=uapi-forward quiet=0";
        kind = Uapi;
        icount = true;
        kvm = false;
        uapi = true;
      }
  | "latency" ->
      {
        name = "latency";
        preset = "release";
        cmdline = "test=latency quiet=0";
        kind = Latency;
        icount = false;
        kvm = true;
        uapi = false;
      }
  | "uapi-bench" ->
      {
        name = "uapi-bench";
        preset = "release";
        cmdline = "test=uapi-forward quiet=0";
        kind = Uapi;
        icount = false;
        kvm = true;
        uapi = false;
      }
  | _ ->
      raise
        (Error.usage
           ("unknown bench gate '" ^ name
          ^ "'; known: shape, uapi, latency, uapi-bench"))

let read_text path =
  match open_in_bin path with
  | channel ->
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
      |> Result.ok
  | exception Sys_error _ -> Error ("cannot read serial log " ^ path)

let is_digit character = character >= '0' && character <= '9'

(* [std::from_chars] for [long long]: an optional minus, then digits, and the
   whole scalar consumed. Hex, a plus sign and underscores are not numbers. *)
let parse_integer text =
  let length = String.length text in
  if length = 0 then None
  else
    let start = if text.[0] = '-' then 1 else 0 in
    if start = length then None
    else if
      not (String.for_all is_digit (String.sub text start (length - start)))
    then None
    else Int64.of_string_opt text

(* Splits one line into [key=value] tokens. A token with no '=' or an empty
   key is skipped; a later duplicate key does not replace the first, as
   [std::map::emplace] does not. *)
let collect_tokens tail =
  let summary = ref [] in
  List.iter
    (fun token ->
      match String.index_opt token '=' with
      | Some equals when equals > 0 ->
          let key = String.sub token 0 equals in
          if not (List.mem_assoc key !summary) then
            summary :=
              ( key,
                String.sub token (equals + 1) (String.length token - equals - 1)
              )
              :: !summary
      | _ -> ())
    (String.split_on_char ' ' tail);
  List.rev !summary

(* The last [dread: <kind> key=value ...] line wins; a trailing carriage return
   is stripped first. *)
let parse_summary text kind =
  let prefix = "dread: " ^ to_string kind ^ " " in
  let summary = ref [] in
  let seen = ref false in
  List.iter
    (fun line ->
      let line =
        if String.length line > 0 && line.[String.length line - 1] = '\r' then
          String.sub line 0 (String.length line - 1)
        else line
      in
      if String.starts_with ~prefix line then begin
        summary :=
          collect_tokens
            (String.sub line (String.length prefix)
               (String.length line - String.length prefix));
        seen := true
      end)
    (String.split_on_char '\n' text);
  if not !seen then
    Error
      ("no summary line 'dread: " ^ to_string kind ^ " ...' in the serial log")
  else Ok !summary

let number summary key =
  match List.assoc_opt key summary with
  | None -> Error ("summary has no '" ^ key ^ "'")
  | Some text -> (
      match parse_integer text with
      | Some value -> Ok value
      | None -> Error ("summary '" ^ key ^ "' is not an integer: " ^ text))

let ( let* ) result next =
  match result with Ok value -> next value | Error _ as error -> error

let budget budgets key =
  match List.assoc_opt key budgets with Some value -> value | None -> 0L

let datapath_problems summary budgets uapi =
  let* packets = number summary "packets" in
  let* allocations = number summary "allocs_per_packet" in
  let* copies = number summary "copies_per_packet" in
  let* doorbells = number summary "doorbells" in
  let* cycles = number summary "cycles_per_packet" in
  let* syscalls =
    if uapi then number summary "syscalls_per_packet" else Ok 0L
  in
  let problems = ref [] in
  let compare_equal label value expected =
    if not (Int64.equal value expected) then
      problems :=
        Printf.sprintf "%s %Ld != %Ld" label value expected :: !problems
  in
  compare_equal "packets" packets (budget budgets "shape_packets");
  compare_equal "allocs/packet" allocations
    (budget budgets "allocations_per_packet");
  compare_equal "copies/packet" copies (budget budgets "copies_per_packet");
  let max_per_burst = budget budgets "doorbells_max_per_burst" in
  if Int64.compare max_per_burst 0L <= 0 then
    problems := "doorbells_max_per_burst is not a positive budget" :: !problems
  else begin
    let allowed =
      Int64.div (Int64.sub (Int64.add packets max_per_burst) 1L) max_per_burst
    in
    if Int64.compare doorbells allowed > 0 then
      problems :=
        Printf.sprintf "doorbells %Ld > ceil(packets/%Ld) = %Ld" doorbells
          max_per_burst allowed
        :: !problems
  end;
  if uapi then
    begin if
      not (Int64.equal syscalls (budget budgets "uapi_syscalls_per_packet"))
    then
      problems :=
        Printf.sprintf "syscalls/packet %Ld != %Ld" syscalls
          (budget budgets "uapi_syscalls_per_packet")
        :: !problems
    end;
  let cycle_budget = budget budgets "shape_cycles_per_packet" in
  if Int64.compare cycle_budget 0L > 0 && Int64.compare cycles cycle_budget > 0
  then
    problems :=
      Printf.sprintf "cycles/packet %Ld > shape budget %Ld" cycles cycle_budget
      :: !problems;
  Ok (List.rev !problems)

let latency_problems summary budgets =
  let* _ = number summary "wakeup_p999_us" in
  let* _ = number summary "wakeup_max_us" in
  (* The summary names the metric, the budget file names the field: [rt_]
     prefixes the two wakeup rows and the context switch is [switch_max_us]
     on serial but [context_switch_max_us] in the budget. *)
  let compare summary_key budget_key label =
    let limit = budget budgets budget_key in
    if Int64.equal limit 0L || not (List.mem_assoc summary_key summary) then
      Ok []
    else
      let* value = number summary summary_key in
      if Int64.compare value limit > 0 then
        Ok [ Printf.sprintf "%s %Ld > budget %Ld" label value limit ]
      else Ok []
  in
  let* wakeup_p999 =
    compare "wakeup_p999_us" "rt_wakeup_p999_us" "wakeup_p999_us"
  in
  let* wakeup_max =
    compare "wakeup_max_us" "rt_wakeup_max_us" "wakeup_max_us"
  in
  let* switch =
    compare "switch_max_us" "context_switch_max_us" "switch_max_us"
  in
  let* irq_off = compare "irq_off_max_us" "irq_off_max_us" "irq_off_max_us" in
  let* preempt_off =
    compare "preempt_off_max_us" "preempt_off_max_us" "preempt_off_max_us"
  in
  let* threaded =
    compare "threaded_irq_p999_us" "threaded_irq_p999_us" "threaded_irq_p999_us"
  in
  Ok (wakeup_p999 @ wakeup_max @ switch @ irq_off @ preempt_off @ threaded)

(* [std::stod] consumes leading white space, then the longest number prefix;
   the caller requires the whole value to be consumed. *)
let is_leading_space = function
  | ' ' | '\t' | '\n' | '\r' | '\011' | '\012' -> true
  | _ -> false

let strip_leading text =
  let length = String.length text in
  let first = ref 0 in
  while !first < length && is_leading_space text.[!first] do
    incr first
  done;
  String.sub text !first (length - !first)

let number_fully text =
  let text = strip_leading text in
  if text = "" then false
  else match float_of_string_opt text with Some _ -> true | None -> false

let throughput_problems summary =
  let* packets = number summary "packets" in
  let problems = ref [] in
  if Int64.compare packets 0L <= 0 then
    problems := Printf.sprintf "packets %Ld <= 0" packets :: !problems;
  (match List.assoc_opt "pps" summary with
  | None ->
      problems := "summary has no 'pps' (wall-clock throughput)" :: !problems
  | Some text ->
      if not (number_fully text) then
        problems := ("pps '" ^ text ^ "' is not a number") :: !problems);
  Ok (List.rev !problems)

let rec create_directories path =
  if path <> "" && path <> "." && path <> "/" then
    begin if not (Sys.file_exists path) then begin
      create_directories (Filename.dirname path);
      try Unix.mkdir path 0o777 with Unix.Unix_error _ -> ()
    end
    end

let is_regular path =
  match Unix.stat path with
  | stat -> stat.Unix.st_kind = Unix.S_REG
  | exception Unix.Unix_error _ -> false

let prepare_iso gate =
  Proc.run_checked [ "cmake"; "--preset"; gate.preset ];
  Proc.run_checked
    [ "cmake"; "--build"; "--preset"; gate.preset; "--target"; "vmlinux" ];
  let root = Tree.root () in
  let kernel =
    Filename.concat
      (Filename.concat (Filename.concat root "build") gate.preset)
      "vmlinux"
  in
  if not (is_regular kernel) then
    raise
      (Error.fail
         ("preset " ^ gate.preset ^ " produced no build/" ^ gate.preset
        ^ "/vmlinux"));
  let relative_iso = "build/iso/" ^ gate.name ^ ".iso" in
  create_directories (Filename.concat (Filename.concat root "build") "iso");
  Proc.run_checked
    [
      mkiso;
      "--kernel";
      "build/" ^ gate.preset ^ "/vmlinux";
      "--out";
      relative_iso;
      "--cmdline";
      gate.cmdline;
    ];
  Filename.concat root relative_iso

let publish gate_name summary =
  let markdown = Buffer.create 256 in
  Buffer.add_string markdown "| metric | value |\n| --- | --- |\n";
  List.iter
    (fun (key, value) ->
      Buffer.add_string markdown ("| `" ^ key ^ "` | " ^ value ^ " |\n"))
    (List.sort (fun (left, _) (right, _) -> String.compare left right) summary);
  let contents = Buffer.contents markdown in
  let out_dir =
    Filename.concat (Filename.concat (Tree.root ()) "build") "bench"
  in
  create_directories out_dir;
  let path = Filename.concat out_dir (gate_name ^ ".md") in
  (match open_out_bin path with
  | channel ->
      Fun.protect
        ~finally:(fun () -> close_out_noerr channel)
        (fun () -> output_string channel contents)
  | exception Sys_error _ ->
      raise (Error.usage ("cannot publish the benchmark row for " ^ gate_name)));
  print_string contents

let command argv =
  let parsed =
    Parsed.parse argv
      { Parsed.booleans = []; valued = [ "gate"; "iso"; "serial"; "timeout" ] }
  in
  let gate = gate_for (Parsed.required parsed "gate") in
  let iso =
    if Parsed.has parsed "iso" then Parsed.value parsed "iso" ""
    else prepare_iso gate
  in
  let serial =
    Parsed.value parsed "serial" ("build/serial-" ^ gate.name ^ ".log")
  in
  let boot =
    {
      Qemu.default with
      Qemu.iso;
      serial;
      icount = gate.icount;
      kvm = gate.kvm;
      timeout_s = Parsed.double_value parsed "timeout" 300.0;
      expects = [ "dread: boot ok"; "dread: " ^ to_string gate.kind ^ " " ];
    }
  in
  Qemu.execute boot;
  let text =
    match read_text serial with
    | Ok text -> text
    | Error message -> raise (Error.fail message)
  in
  let summary =
    match parse_summary text gate.kind with
    | Ok summary -> summary
    | Error message -> raise (Error.fail message)
  in
  publish gate.name summary;
  let root = Tree.root () in
  let problems =
    if gate.name = "latency" then
      latency_problems summary
        (Budgets.latency (Filename.concat root latency_budget_path))
    else if gate.name = "uapi-bench" then throughput_problems summary
    else
      datapath_problems summary
        (Budgets.datapath (Filename.concat root datapath_budget_path))
        gate.uapi
  in
  let problems =
    match problems with
    | Ok problems -> problems
    | Error message -> raise (Error.fail message)
  in
  if problems <> [] then begin
    let message = Buffer.create 256 in
    Buffer.add_string message ("gate " ^ gate.name ^ " failed:");
    List.iter
      (fun problem ->
        Buffer.add_string message "\n  - ";
        Buffer.add_string message problem)
      problems;
    raise (Error.fail (Buffer.contents message))
  end;
  Printf.printf "PASS  bench %s\n" gate.name;
  Error.to_int Error.Pass
