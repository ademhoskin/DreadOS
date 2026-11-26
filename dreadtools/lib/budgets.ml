type t = (string * int64) list

let datapath_keys =
  [
    "cycles_per_packet_64b";
    "shape_packets";
    "allocations_per_packet";
    "copies_per_packet";
    "doorbells_max_per_burst";
    "shape_cycles_per_packet";
    "uapi_syscalls_per_packet";
  ]

let latency_keys =
  [
    "rt_wakeup_p999_us";
    "rt_wakeup_max_us";
    "threaded_irq_p999_us";
    "irq_off_max_us";
    "preempt_off_max_us";
    "context_switch_max_us";
  ]

let is_lower character = character >= 'a' && character <= 'z'
let is_digit character = character >= '0' && character <= '9'

let key_character character =
  is_lower character || is_digit character || character = '_'

let key_shaped key =
  String.length key > 0 && is_lower key.[0] && String.for_all key_character key

let is_blank character = character = ' ' || character = '\t' || character = '\r'

let strip text =
  let length = String.length text in
  let first = ref 0 in
  while !first < length && is_blank text.[!first] do
    incr first
  done;
  if !first = length then ""
  else begin
    let last = ref (length - 1) in
    while !last > !first && is_blank text.[!last] do
      decr last
    done;
    String.sub text !first (!last - !first + 1)
  end

(* The C++ error text reaches the terminal through [std::exception::what()] and
   a [std::string_view] built from its [const char*], so it stops at the first
   NUL. Hostile input must report the same bytes rather than a longer line. *)
let truncate_at_nul text =
  match String.index_opt text '\000' with
  | Some stop -> String.sub text 0 stop
  | None -> text

let reject origin line message =
  raise
    (Error.fail
       (truncate_at_nul (Printf.sprintf "%s:%d: %s" origin line message)))

let parse_integer raw =
  let length = String.length raw in
  if length = 0 then None
  else begin
    let start = if raw.[0] = '-' then 1 else 0 in
    if start = length then None
    else
      let digits = ref true in
      for index = start to length - 1 do
        if not (is_digit raw.[index]) then digits := false
      done;
      if not !digits then None else Int64.of_string_opt raw
  end

let parse lines origin =
  let values = ref [] in
  List.iteri
    (fun index line ->
      let number = index + 1 in
      let line =
        match String.index_opt line '#' with
        | Some comment -> String.sub line 0 comment
        | None -> line
      in
      let line = strip line in
      if line <> "" then begin
        let key, raw =
          match String.index_opt line '=' with
          | Some equals ->
              ( strip (String.sub line 0 equals),
                strip
                  (String.sub line (equals + 1)
                     (String.length line - equals - 1)) )
          | None -> reject origin number ("expected 'key = value', got: " ^ line)
        in
        if not (key_shaped key) then
          reject origin number ("bad key '" ^ key ^ "'");
        if List.mem_assoc key !values then
          reject origin number ("duplicate key '" ^ key ^ "'");
        let value =
          match parse_integer raw with
          | Some value -> value
          | None ->
              reject origin number ("'" ^ key ^ "' is not an integer: " ^ raw)
        in
        if Int64.compare value 0L < 0 then
          reject origin number ("'" ^ key ^ "' is negative");
        values := (key, value) :: !values
      end)
    lines;
  List.sort (fun (left, _) (right, _) -> String.compare left right) !values

let read_text path =
  let channel =
    try open_in_bin path
    with Sys_error _ -> raise (Error.missing ("cannot read " ^ path))
  in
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

let split_lines text =
  if text = "" then []
  else
    match List.rev (String.split_on_char '\n' text) with
    | "" :: rest -> List.rev rest
    | parts -> List.rev parts

let read_file path = parse (split_lines (read_text path)) path

let require_value values origin key =
  match List.assoc_opt key values with
  | Some value -> value
  | None -> raise (Error.fail (origin ^ " has no budget '" ^ key ^ "'"))

let datapath path =
  let values = read_file path in
  List.map (fun key -> (key, require_value values path key)) datapath_keys

let latency path =
  let values = read_file path in
  List.map (fun key -> (key, require_value values path key)) latency_keys

let command argv =
  let _ = Parsed.parse argv { Parsed.booleans = [ "check" ]; valued = [] } in
  let files = Tree.list "dreados/tests/budgets" [ ".txt" ] in
  if files = [] then
    raise (Error.missing "dreados/tests/budgets has no budget files");
  let problems = ref [] in
  List.iter
    (fun relative ->
      let name = Filename.basename relative in
      let values = read_file (Filename.concat (Tree.root ()) relative) in
      let required =
        if name = "datapath.txt" then datapath_keys
        else if name = "latency.txt" then latency_keys
        else []
      in
      List.iter
        (fun key ->
          if not (List.mem_assoc key values) then
            problems := (name ^ " is missing '" ^ key ^ "'") :: !problems)
        required;
      List.iter
        (fun (key, value) ->
          Printf.printf "%-16s %-28s %s\n" name key (Int64.to_string value))
        values)
    files;
  if !problems <> [] then begin
    List.iter
      (fun problem -> Printf.eprintf "budgets: %s\n" problem)
      (List.rev !problems);
    raise
      (Error.fail
         (string_of_int (List.length !problems) ^ " budget problem(s)"))
  end;
  Printf.printf "PASS  budgets: %d file(s) complete\n" (List.length files);
  Error.to_int Error.Pass
