let skipped_name name = name = ".git" || name = "build" || name = "node_modules"

let is_regular path =
  match Unix.stat path with
  | stat -> stat.Unix.st_kind = Unix.S_REG
  | exception Unix.Unix_error _ -> false

let normalize path =
  let absolute = String.length path > 0 && path.[0] = '/' in
  let parts = String.split_on_char '/' path in
  let stack =
    List.fold_left
      (fun stack part ->
        match part with
        | "" | "." -> stack
        | ".." -> (
            match stack with
            | [] -> if absolute then [] else [ ".." ]
            | _ :: rest -> rest)
        | part -> part :: stack)
      [] parts
  in
  let joined = String.concat "/" (List.rev stack) in
  if absolute then "/" ^ joined else if joined = "" then "." else joined

let find_root ~start ~env_root =
  if env_root <> "" then Some (normalize env_root)
  else
    let candidate =
      if Filename.is_relative start then
        normalize (Filename.concat (Sys.getcwd ()) start)
      else normalize start
    in
    let rec walk candidate =
      if
        is_regular (Filename.concat candidate "justfile")
        && is_regular (Filename.concat candidate "CMakeLists.txt")
      then Some candidate
      else
        let parent = Filename.dirname candidate in
        if parent = candidate then None else walk parent
    in
    walk candidate

let root_cell =
  lazy
    (let start =
       match Sys.getcwd () with
       | cwd -> cwd
       | exception Sys_error message ->
           raise
             (Error.missing ("cannot read the working directory: " ^ message))
     in
     let env_root = Option.value (Sys.getenv_opt "DREAD_ROOT") ~default:"" in
     match find_root ~start ~env_root with
     | Some root -> root
     | None ->
         raise
           (Error.missing
              "cannot find the repository root: no ancestor has both justfile \
               and CMakeLists.txt, and DREAD_ROOT is unset"))

let root () = Lazy.force root_cell

let build_index root =
  let found = ref [] in
  let rec walk directory relative =
    let entries =
      match Sys.readdir directory with
      | entries -> entries
      | exception Sys_error message ->
          (* A nested directory the walker cannot open is skipped, as
             [recursive_directory_iterator] skips a failed increment. Only the
             root itself is fatal. [Sys_error] already carries the path as
             ["<path>: <reason>"], and the C++ message names the root once, so
             strip the prefix rather than prepending the path again. *)
          if relative = "" then
            let prefix = directory ^ ": " in
            let reason =
              if String.starts_with ~prefix message then
                String.sub message (String.length prefix)
                  (String.length message - String.length prefix)
              else message
            in
            raise (Error.missing ("cannot walk " ^ root ^ ": " ^ reason))
          else [||]
    in
    Array.iter
      (fun name ->
        let path = Filename.concat directory name in
        let relative = if relative = "" then name else relative ^ "/" ^ name in
        (* [lstat], as [recursive_directory_iterator] does not follow directory
           symlinks: a symlink to a directory is neither entered nor indexed,
           while a symlink to a regular file is indexed under its link name. *)
        match Unix.lstat path with
        | stat ->
            if stat.Unix.st_kind = Unix.S_DIR then
              begin if not (skipped_name name) then walk path relative
              end
            else if stat.Unix.st_kind = Unix.S_REG then
              found := relative :: !found
            else if stat.Unix.st_kind = Unix.S_LNK then
              begin match Unix.stat path with
              | target ->
                  if target.Unix.st_kind = Unix.S_DIR then ()
                  else if target.Unix.st_kind = Unix.S_REG then
                    found := relative :: !found
              | exception Unix.Unix_error _ -> ()
              end
        | exception Unix.Unix_error _ -> ())
      entries
  in
  walk root "";
  List.sort String.compare !found

let files_cell = lazy (build_index (root ()))
let files () = Lazy.force files_cell

let starts_with path prefix =
  if not (String.starts_with ~prefix path) then false
  else if String.length path = String.length prefix || prefix = "" then true
  else
    prefix.[String.length prefix - 1] = '/' || path.[String.length prefix] = '/'

let matches_suffix path suffixes =
  let name = Filename.basename path in
  List.exists (fun suffix -> String.ends_with ~suffix name) suffixes

let any_under files directory suffixes =
  List.exists
    (fun relative ->
      starts_with relative directory && matches_suffix relative suffixes)
    files

let under directory suffixes = any_under (files ()) directory suffixes
let has_file relative = is_regular (Filename.concat (root ()) relative)

let list directory suffixes =
  List.filter
    (fun relative ->
      starts_with relative directory && matches_suffix relative suffixes)
    (files ())
