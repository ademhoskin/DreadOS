let word_character character =
  (character >= 'a' && character <= 'z')
  || (character >= 'A' && character <= 'Z')
  || (character >= '0' && character <= '9')
  || character = '_' || character = '-'

let recipe_character character =
  let lower = character >= 'a' && character <= 'z' in
  let digit = character >= '0' && character <= '9' in
  lower || digit || character = '-'

let recipe_shaped token =
  String.length token > 0
  && token.[0] >= 'a'
  && token.[0] <= 'z'
  && String.for_all recipe_character token

let read_all path =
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

let recipes_from_just () =
  if not (Proc.on_path "just") then
    raise (Error.missing "just is not in PATH (run inside the devshell)");
  let result = Proc.capture [ "just"; "--summary" ] in
  if result.Proc.status <> 0 then
    raise (Error.usage ("`just --summary` failed: " ^ result.Proc.output));
  let output = result.Proc.output in
  let length = String.length output in
  let names = ref [] in
  let position = ref 0 in
  while !position < length do
    while !position < length && not (word_character output.[!position]) do
      incr position
    done;
    let start = !position in
    while !position < length && word_character output.[!position] do
      incr position
    done;
    if !position > start then
      names := String.sub output start (!position - start) :: !names
  done;
  !names

let find_sub text needle from =
  let length = String.length text in
  let width = String.length needle in
  let rec walk index =
    if index + width > length then None
    else if String.sub text index width = needle then Some index
    else walk (index + 1)
  in
  walk from

(** Records every [just <recipe>] call in one [run:] string. The parser already
    removed comments and resolved the document structure, so a mention of the
    justfile elsewhere is not a call. *)
let recipe_calls text recipes found name =
  let length = String.length text in
  let rec walk position =
    match find_sub text "just" position with
    | None -> ()
    | Some start ->
        let boundary_before =
          start = 0 || not (word_character text.[start - 1])
        in
        let after = start + 4 in
        let call =
          after < length && (text.[after] = ' ' || text.[after] = '\t')
        in
        let cursor = ref after in
        while
          !cursor < length && (text.[!cursor] = ' ' || text.[!cursor] = '\t')
        do
          incr cursor
        done;
        let token_start = !cursor in
        while !cursor < length && word_character text.[!cursor] do
          incr cursor
        done;
        let token = String.sub text token_start (!cursor - token_start) in
        if
          call && boundary_before && !cursor > token_start
          && recipe_shaped token
          && not (List.mem token recipes)
        then
          found :=
            (name ^ ": calls `just " ^ token ^ "`, which is not a recipe")
            :: !found;
        walk (start + 4)
  in
  walk 0

let scalar_value = function
  | `Scalar { Yaml.value; _ } -> Some value
  | _ -> None

(* ocaml-yaml keeps an alias as [`Alias name`] and does not expand it; yaml-cpp
   resolves it. The linter cannot know what an alias refers to, so it says so
   instead of treating the aliased job as an empty or non-map node. *)
let alias_name node =
  let rec find (node : Yaml.yaml) =
    match node with
    | `Alias name -> Some name
    | `Scalar _ -> None
    | `A { Yaml.s_members; _ } -> List.find_map find s_members
    | `O { Yaml.m_members; _ } ->
        List.find_map
          (fun (key, value) ->
            match find key with Some name -> Some name | None -> find value)
          m_members
  in
  find node

let lookup node key =
  match node with
  | `O { Yaml.m_members; _ } ->
      let rec walk = function
        | [] -> None
        | (name, value) :: rest -> (
            match scalar_value name with
            | Some name when name = key -> Some value
            | _ -> walk rest)
      in
      walk m_members
  | _ -> None

let problems name text recipes =
  let found = ref [] in
  let push problem = found := problem :: !found in
  (match Yaml.yaml_of_string text with
  | Error (`Msg message) -> push (name ^ ": invalid YAML: " ^ message)
  | Ok document -> (
      match alias_name document with
      | Some anchor ->
          push
            (Printf.sprintf
               "%s: aliases are not supported by this linter (anchor '%s')" name
               anchor)
      | None -> (
          match document with
          | `O _ -> (
              match lookup document "jobs" with
              | Some (`O { Yaml.m_members = jobs; _ }) when jobs <> [] ->
                  List.iter
                    (fun (key, body) ->
                      (* The C++ binary calls [entry.first.as<std::string>()]
                         here. A non-scalar key makes that throw, which aborts
                         with "internal error" and exit 2; reporting it is more
                         useful than copying a crash, so this is an intentional
                         divergence. *)
                      match scalar_value key with
                      | None ->
                          push
                            (Printf.sprintf "%s: a job key is not a scalar" name)
                      | Some job -> (
                          match body with
                          | `O _ -> (
                              if lookup body "runs-on" = None then
                                push
                                  (Printf.sprintf
                                     "%s: job '%s' has no `runs-on:`" name job);
                              if lookup body "timeout-minutes" = None then
                                push
                                  (Printf.sprintf
                                     "%s: job '%s' has no `timeout-minutes:`"
                                     name job);
                              match lookup body "steps" with
                              | Some (`A { Yaml.s_members = steps; _ }) ->
                                  List.iter
                                    (fun step ->
                                      match lookup step "run" with
                                      | Some (`Scalar { Yaml.value; _ }) ->
                                          recipe_calls value recipes found name
                                      | _ -> ())
                                    steps
                              | _ -> ())
                          | _ ->
                              push
                                (Printf.sprintf "%s: job '%s' is not a map" name
                                   job)))
                    jobs
              | _ -> push (name ^ ": no `jobs:`"))
          | _ -> push (name ^ ": not a YAML map")))
  | exception _ -> push (name ^ ": invalid YAML: cannot parse"));
  List.rev !found

let command argv =
  let _ = Parsed.parse argv { Parsed.booleans = []; valued = [] } in
  let files = Tree.list ".forgejo/workflows" [ ".yml"; ".yaml" ] in
  if files = [] then
    raise (Error.missing ".forgejo/workflows has no workflow files");
  let recipes = recipes_from_just () in
  let found = ref [] in
  List.iter
    (fun relative ->
      let text = read_all (Filename.concat (Tree.root ()) relative) in
      let file_problems = problems (Filename.basename relative) text recipes in
      found := List.rev_append file_problems !found)
    files;
  let found = List.rev !found in
  if found <> [] then begin
    List.iter (fun problem -> Printf.eprintf "workflows: %s\n" problem) found;
    raise
      (Error.fail (string_of_int (List.length found) ^ " workflow problem(s)"))
  end;
  Printf.printf "PASS  workflows: %d file(s)\n" (List.length files);
  Error.to_int Error.Pass
