let tidy_valued = [ "compile-commands"; "jobs" ]

(* The formatter's C++ suffix family (format_check.ml): .c, .cc, .cpp, .cxx,
   .h, .hh, .hpp, .hxx, .inl. Everything else in the database is not a
   translation unit clang-tidy can parse, notably assembly (.S, .s, .asm)
   that the ASM language adds to compile_commands.json. *)
let lint_suffixes =
  [ ".c"; ".cc"; ".cpp"; ".cxx"; ".h"; ".hh"; ".hpp"; ".hxx"; ".inl" ]

let is_lintable file =
  List.exists (fun suffix -> Filename.check_suffix file suffix) lint_suffixes

let find_sub text needle from =
  let length = String.length text in
  let width = String.length needle in
  let rec walk index =
    if index + width > length then None
    else if String.sub text index width = needle then Some index
    else walk (index + 1)
  in
  walk from

let read_text path =
  let channel =
    try open_in_bin path
    with Sys_error _ -> raise (Error.usage ("cannot read " ^ path))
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

let parse_json text =
  try Yojson.Safe.from_string text
  with Yojson.Json_error message ->
    raise (Error.fail ("invalid compile database: " ^ message))

let units text =
  match parse_json text with
  | `List entries ->
      let seen = Hashtbl.create 16 in
      List.filter_map
        (fun entry ->
          match entry with
          | `Assoc fields -> (
              match List.assoc_opt "file" fields with
              | Some (`String file) ->
                  if (not (is_lintable file)) || Hashtbl.mem seen file then None
                  else begin
                    Hashtbl.add seen file ();
                    Some file
                  end
              | _ -> None)
          | _ -> None)
        entries
  | _ -> raise (Error.fail "compile database is not a JSON array")

let compiler text =
  let database =
    try Some (Yojson.Safe.from_string text) with Yojson.Json_error _ -> None
  in
  match database with
  | Some (`List entries) ->
      let rec earliest = function
        | [] -> "clang++"
        | entry :: rest -> (
            match entry with
            | `Assoc fields -> (
                match List.assoc_opt "command" fields with
                | Some (`String command) -> (
                    match String.index_opt command ' ' with
                    | Some space -> String.sub command 0 space
                    | None -> command)
                | _ -> earliest rest)
            | _ -> earliest rest)
      in
      let word = earliest entries in
      if word = "" then "clang++" else word
  | _ -> "clang++"

let is_trimmed character =
  character = ' ' || character = '\t' || character = '\r'

let trim text =
  let length = String.length text in
  let first = ref 0 in
  while !first < length && is_trimmed text.[!first] do
    incr first
  done;
  let last = ref (length - 1) in
  while !last >= !first && is_trimmed text.[!last] do
    decr last
  done;
  String.sub text !first (!last - !first + 1)

let split_lines text =
  if text = "" then []
  else
    match List.rev (String.split_on_char '\n' text) with
    | "" :: rest -> List.rev rest
    | parts -> List.rev parts

let system_includes verbose_output =
  let block_begin = "#include <...> search starts here:" in
  let block_end = "End of search list." in
  match find_sub verbose_output block_begin 0 with
  | None -> []
  | Some start ->
      let from = start + String.length block_begin in
      let stop =
        match find_sub verbose_output block_end from with
        | Some stop -> stop
        | None -> String.length verbose_output
      in
      let block = String.sub verbose_output from (stop - from) in
      let seen = Hashtbl.create 16 in
      List.filter_map
        (fun line ->
          let line = trim line in
          if line = "" || String.contains line '(' || Filename.is_relative line
          then None
          else if Hashtbl.mem seen line then None
          else begin
            Hashtbl.add seen line ();
            Some line
          end)
        (split_lines block)

let hardware_jobs () =
  let from_cpuinfo () =
    let channel = open_in "/proc/cpuinfo" in
    let count = ref 0 in
    (try
       while true do
         let line = input_line channel in
         if String.starts_with ~prefix:"processor" line then incr count
       done
     with End_of_file -> close_in_noerr channel);
    if !count > 0 then !count else 1
  in
  match from_cpuinfo () with count -> count | exception Sys_error _ -> 1

let absolute path =
  if Filename.is_relative path then Filename.concat (Sys.getcwd ()) path
  else path

let is_regular path =
  match Unix.stat path with
  | stat -> stat.Unix.st_kind = Unix.S_REG
  | exception Unix.Unix_error _ -> false

let command argv =
  let parsed =
    Parsed.parse argv { Parsed.booleans = []; valued = tidy_valued }
  in
  let database =
    Parsed.value parsed "compile-commands" "build/debug/compile_commands.json"
  in
  if not (is_regular database) then begin
    Printf.printf "SKIP  tidy: no compile database at %s yet\n" database;
    Error.to_int Error.Pass
  end
  else
    let text = read_text database in
    let files = units text in
    if files = [] then begin
      Printf.printf "SKIP  tidy: no translation units in %s\n" database;
      Error.to_int Error.Pass
    end
    else begin
      let directory = Filename.dirname (absolute database) in
      let requested = Parsed.int_value parsed "jobs" (hardware_jobs ()) in
      let jobs = if requested < 1 then 1 else requested in
      (* clang-tidy is not the compiler wrapper: ask the database's compiler
         for its search list and feed it to every unit. A failed probe is not
         fatal here. *)
      let compiler = compiler text in
      let includes =
        let probe =
          Proc.capture
            [ compiler; "-E"; "-x"; "c++"; "-std=c++23"; "-v"; "/dev/null" ]
        in
        if probe.Proc.status = 0 then
          List.map
            (fun path -> "--extra-arg-before=-isystem" ^ path)
            (system_includes probe.Proc.output)
        else []
      in
      let units = Array.of_list files in
      let commands =
        Array.map
          (fun unit ->
            [ "clang-tidy"; "-p"; directory; "--quiet" ] @ includes @ [ unit ])
          units
      in
      let total = Array.length units in
      let results = Array.make total None in
      let active : (int * Proc.capture) Queue.t = Queue.create () in
      let next = ref 0 in
      let launch () =
        while Queue.length active < jobs && !next < total do
          let index = !next in
          incr next;
          Queue.add (index, Proc.start_capture commands.(index)) active
        done
      in
      (try
         launch ();
         while not (Queue.is_empty active) do
           let index, job = Queue.pop active in
           results.(index) <- Some (Proc.finish_capture job);
           launch ()
         done
       with other ->
         Queue.iter
           (fun (_, job) -> try ignore (Proc.finish_capture job) with _ -> ())
           active;
         raise other);
      let failures =
        Array.to_list
          (Array.mapi
             (fun index result ->
               match result with
               | Some result when result.Proc.status <> 0 ->
                   Some
                     ("clang-tidy failed: " ^ units.(index) ^ "\n"
                    ^ result.Proc.output)
               | _ -> None)
             results)
        |> List.filter_map Fun.id
      in
      List.iter (fun failure -> Printf.eprintf "%s\n" failure) failures;
      if failures <> [] then
        raise
          (Error.fail
             (string_of_int (List.length failures)
             ^ " translation unit(s) are not tidy"));
      Printf.printf "PASS  tidy: %d translation unit(s)\n" (List.length files);
      Error.to_int Error.Pass
    end
