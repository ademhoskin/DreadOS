let tidy_valued = [ "compile-commands"; "jobs" ]
let tidy_booleans = [ "verbose" ]

(* The formatter's C++ suffix family (format_check.ml): .c, .cc, .cpp, .cxx,
   .h, .hh, .hpp, .hxx, .inl. Everything else in the database is not a
   translation unit clang-tidy can parse, notably assembly (.S, .s, .asm)
   that the ASM language adds to compile_commands.json. *)
let lint_suffixes =
  [ ".c"; ".cc"; ".cpp"; ".cxx"; ".h"; ".hh"; ".hpp"; ".hxx"; ".inl" ]

let is_lintable file =
  List.exists (fun suffix -> Filename.check_suffix file suffix) lint_suffixes

let read_text path =
  try Text.read_file path
  with Sys_error _ -> raise (Error.usage ("cannot read " ^ path))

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

let system_includes verbose_output =
  let block_begin = "#include <...> search starts here:" in
  let block_end = "End of search list." in
  match Text.find_sub verbose_output block_begin 0 with
  | None -> []
  | Some start ->
      let from = start + String.length block_begin in
      let stop =
        match Text.find_sub verbose_output block_end from with
        | Some stop -> stop
        | None -> String.length verbose_output
      in
      let block = String.sub verbose_output from (stop - from) in
      let seen = Hashtbl.create 16 in
      List.filter_map
        (fun line ->
          let line = Text.trim line in
          if line = "" || String.contains line '(' || Filename.is_relative line
          then None
          else if Hashtbl.mem seen line then None
          else begin
            Hashtbl.add seen line ();
            Some line
          end)
        (Text.lines block)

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

let normalise path =
  match Unix.realpath path with
  | resolved -> resolved
  | exception Unix.Unix_error _ -> absolute path

let merge databases =
  let seen = Hashtbl.create 32 in
  List.concat_map
    (fun (directory, files) ->
      List.filter_map
        (fun file ->
          let key = normalise file in
          if Hashtbl.mem seen key then None
          else begin
            Hashtbl.add seen key ();
            Some (directory, file)
          end)
        files)
    databases

let plural count word = if count = 1 then word else word ^ "s"

let command_of fields =
  match List.assoc_opt "command" fields with
  | Some (`String command) -> Some command
  | _ -> (
      match List.assoc_opt "arguments" fields with
      | Some (`List arguments) ->
          Some
            (String.concat " "
               (List.filter_map
                  (function `String argument -> Some argument | _ -> None)
                  arguments))
      | _ -> None)

(* A diagnostic whose file is under a directory the unit itself marked
   [-isystem] is a third-party defect. clang-tidy normally drops those, but a
   diagnostic produced through a macro expansion inside the header escapes that
   filter, so the gate has to recognise the directory explicitly. *)
let system_dirs text =
  let dirs = Hashtbl.create 8 in
  let add dir = Hashtbl.replace dirs (normalise dir) () in
  let scan command =
    let tokens =
      String.split_on_char ' ' command |> List.filter (fun token -> token <> "")
    in
    let rec go = function
      | [] -> ()
      | "-isystem" :: dir :: rest ->
          add dir;
          go rest
      | token :: rest ->
          let prefix = "-isystem" in
          if
            String.length token > String.length prefix
            && String.starts_with ~prefix token
          then
            add
              (String.sub token (String.length prefix)
                 (String.length token - String.length prefix));
          go rest
    in
    go tokens
  in
  (match parse_json text with
  | `List entries ->
      List.iter
        (fun entry ->
          match entry with
          | `Assoc fields -> (
              match command_of fields with
              | Some command -> scan command
              | None -> ())
          | _ -> ())
        entries
  | _ -> ());
  Hashtbl.fold (fun dir () accumulated -> dir :: accumulated) dirs []

let diagnostic_location line =
  let marker =
    match Text.find_sub line ": error:" 0 with
    | Some at -> Some at
    | None -> Text.find_sub line ": warning:" 0
  in
  match marker with
  | None -> None
  | Some at -> (
      let location = String.sub line 0 at in
      match String.rindex_opt location ':' with
      | None -> Some location
      | Some column -> (
          match String.rindex_opt (String.sub location 0 column) ':' with
          | None -> Some location
          | Some file -> Some (String.sub location 0 file)))

let is_under dir path =
  let dir = if String.ends_with ~suffix:"/" dir then dir else dir ^ "/" in
  String.starts_with ~prefix:dir path

let only_system_diagnostics output dirs =
  let files = List.filter_map diagnostic_location (Text.lines output) in
  files <> []
  && List.for_all
       (fun file -> List.exists (fun dir -> is_under dir file) dirs)
       files

let command argv =
  let parsed =
    Parsed.parse argv { Parsed.booleans = tidy_booleans; valued = tidy_valued }
  in
  let requested =
    match Parsed.values parsed "compile-commands" with
    | [] -> [ "build/debug/compile_commands.json" ]
    | paths -> paths
  in
  let present = List.filter is_regular requested in
  if present = [] then begin
    Printf.printf "SKIP  tidy: no compile database at %s yet\n"
      (String.concat ", " requested);
    Error.to_int Error.Pass
  end
  else begin
    let sources =
      List.map
        (fun database ->
          let text = read_text database in
          (Filename.dirname (absolute database), text, units text))
        present
    in
    let plan =
      merge (List.map (fun (directory, _, files) -> (directory, files)) sources)
    in
    if plan = [] then begin
      Printf.printf "SKIP  tidy: no translation units in %s\n"
        (String.concat ", " present);
      Error.to_int Error.Pass
    end
    else begin
      let requested = Parsed.int_value parsed "jobs" (hardware_jobs ()) in
      let jobs = if requested < 1 then 1 else requested in
      (* clang-tidy is not the compiler wrapper: ask each database's compiler
         for its search list and feed it to that database's units. A failed
         probe is not fatal here. *)
      let includes = Hashtbl.create 4 in
      List.iter
        (fun (directory, text, _) ->
          if not (Hashtbl.mem includes directory) then begin
            let probe =
              Proc.capture
                [
                  compiler text;
                  "-E";
                  "-x";
                  "c++";
                  "-std=c++23";
                  "-v";
                  "/dev/null";
                ]
            in
            let flags =
              if probe.Proc.status = 0 then
                List.map
                  (fun path -> "--extra-arg-before=-isystem" ^ path)
                  (system_includes probe.Proc.output)
              else []
            in
            Hashtbl.add includes directory flags
          end)
        sources;
      let flags_of directory =
        Option.value (Hashtbl.find_opt includes directory) ~default:[]
      in
      let system = Hashtbl.create 4 in
      List.iter
        (fun (directory, text, _) ->
          if not (Hashtbl.mem system directory) then
            Hashtbl.add system directory (system_dirs text))
        sources;
      let system_of directory =
        Option.value (Hashtbl.find_opt system directory) ~default:[]
      in
      let units = Array.of_list plan in
      let commands =
        Array.map
          (fun (directory, unit) ->
            [ "clang-tidy"; "-p"; directory; "--quiet" ]
            @ flags_of directory @ [ unit ])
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
               | Some result
                 when result.Proc.status <> 0
                      && not
                           (only_system_diagnostics result.Proc.output
                              (system_of (fst units.(index)))) ->
                   Some
                     ("clang-tidy failed: "
                     ^ snd units.(index)
                     ^ "\n" ^ result.Proc.output)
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
      let databases = List.sort_uniq compare (List.map fst plan) in
      if Parsed.has parsed "verbose" then
        Array.iter
          (fun (directory, unit) ->
            Printf.printf "tidy: %s %s\n" directory unit)
          units;
      Printf.printf "PASS  tidy: %d %s, %d %s\n" (List.length databases)
        (plural (List.length databases) "database")
        (Array.length units)
        (plural (Array.length units) "unit");
      Error.to_int Error.Pass
    end
  end
