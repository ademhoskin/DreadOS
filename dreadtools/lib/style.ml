type kind =
  | File
  | Namespace of string
  | Class of string
  | Function of string
  | Block

type node = { id : int; kind : kind; parent : int option }
type token_kind = Ident | Punct

type token = {
  t_text : string;
  t_line : int;
  t_column : int;
  token_kind : token_kind;
}

type violation = { path : string; line : int; reason : string }

let is_ident_start character =
  (character >= 'a' && character <= 'z')
  || (character >= 'A' && character <= 'Z')
  || character = '_'

let is_ident_char character =
  is_ident_start character || (character >= '0' && character <= '9')

let is_space character = character = ' ' || character = '\t' || character = '\r'

let trim text =
  let length = String.length text in
  let first = ref 0 in
  while !first < length && is_space text.[!first] do
    incr first
  done;
  let last = ref (length - 1) in
  while !last >= !first && is_space text.[!last] do
    decr last
  done;
  String.sub text !first (!last - !first + 1)

let find_sub text needle from =
  let length = String.length text in
  let width = String.length needle in
  let rec walk index =
    if index + width > length then None
    else if String.sub text index width = needle then Some index
    else walk (index + 1)
  in
  walk from

let starts_with_word text word =
  let width = String.length word in
  String.length text >= width
  && String.sub text 0 width = word
  && (String.length text = width || not (is_ident_char text.[width]))

let count_sub text needle =
  let rec walk index count =
    match find_sub text needle index with
    | None -> count
    | Some position -> walk (position + String.length needle) (count + 1)
  in
  walk 0 0

let last_component text =
  match find_sub text "::" 0 with
  | None -> text
  | Some _ ->
      let width = String.length text in
      let rec walk index last =
        if index >= width then last
        else if text.[index] = ':' then walk (index + 1) (index + 1)
        else walk (index + 1) last
      in
      let start = walk 0 0 in
      String.sub text start (width - start)

let valid_qualified text =
  let width = String.length text in
  width > 0
  && String.for_all
       (fun character -> is_ident_char character || character = ':')
       text
  && String.sub text (width - 1) 1 <> ":"

(* Blank comments and literals, keeping the newlines and the byte positions so
   a scan still reports the original column. *)
let sanitize text =
  let length = String.length text in
  let out = Bytes.of_string text in
  let blank index = if text.[index] <> '\n' then Bytes.set out index ' ' in
  let blank_range first last =
    for index = first to last - 1 do
      blank index
    done
  in
  let index = ref 0 in
  while !index < length do
    let character = text.[!index] in
    if character = '/' && !index + 1 < length && text.[!index + 1] = '/' then begin
      while !index < length && text.[!index] <> '\n' do
        blank !index;
        incr index
      done
    end
    else if character = '/' && !index + 1 < length && text.[!index + 1] = '*'
    then begin
      blank !index;
      blank (!index + 1);
      index := !index + 2;
      let closed = ref false in
      while !index < length && not !closed do
        if !index + 1 < length && text.[!index] = '*' && text.[!index + 1] = '/'
        then begin
          blank !index;
          blank (!index + 1);
          index := !index + 2;
          closed := true
        end
        else begin
          blank !index;
          incr index
        end
      done
    end
    else if character = 'R' && !index + 1 < length && text.[!index + 1] = '"'
    then begin
      let delimiter_start = !index + 2 in
      let delimiter_end = ref delimiter_start in
      while
        !delimiter_end < length
        && text.[!delimiter_end] <> '('
        && !delimiter_end - delimiter_start < 16
        && (not (is_space text.[!delimiter_end]))
        && text.[!delimiter_end] <> '"'
      do
        incr delimiter_end
      done;
      let closing =
        ")"
        ^ String.sub text delimiter_start (!delimiter_end - delimiter_start)
        ^ "\""
      in
      match
        find_sub text closing
          (if !delimiter_end < length then !delimiter_end + 1 else length)
      with
      | Some stop ->
          blank_range !index (stop + String.length closing);
          index := stop + String.length closing
      | None ->
          blank_range !index length;
          index := length
    end
    else if character = '"' then begin
      blank !index;
      incr index;
      let closed = ref false in
      while !index < length && not !closed do
        if text.[!index] = '\\' then begin
          blank !index;
          incr index;
          if !index < length then begin
            blank !index;
            incr index
          end
        end
        else if text.[!index] = '"' then begin
          blank !index;
          incr index;
          closed := true
        end
        else begin
          blank !index;
          incr index
        end
      done
    end
    else if
      character = '\'' && (!index = 0 || not (is_ident_char text.[!index - 1]))
    then begin
      blank !index;
      incr index;
      let closed = ref false in
      while !index < length && not !closed do
        if text.[!index] = '\\' then begin
          blank !index;
          incr index;
          if !index < length then begin
            blank !index;
            incr index
          end
        end
        else if text.[!index] = '\'' then begin
          blank !index;
          incr index;
          closed := true
        end
        else if text.[!index] = '\n' then closed := true
        else begin
          blank !index;
          incr index
        end
      done
    end
    else incr index
  done;
  Bytes.to_string out

(* A preprocessor line, and the continuation lines of a macro, carry no scope
   the scanner can trust; skip their tokens. *)
let preprocessor_lines lines =
  let count = Array.length lines in
  let marked = Array.make count false in
  let index = ref 0 in
  while !index < count do
    let statement = trim lines.(!index) in
    if String.length statement > 0 && statement.[0] = '#' then begin
      let continuing = ref true in
      while !continuing && !index < count do
        marked.(!index) <- true;
        let line = lines.(!index) in
        continuing :=
          String.length line > 0 && line.[String.length line - 1] = '\\';
        incr index
      done
    end
    else incr index
  done;
  marked

let tokens_of lines preprocessor =
  let tokens = ref [] in
  let add text line column token_kind =
    tokens :=
      { t_text = text; t_line = line; t_column = column; token_kind } :: !tokens
  in
  Array.iteri
    (fun line_index line ->
      if not preprocessor.(line_index) then begin
        let length = String.length line in
        let index = ref 0 in
        while !index < length do
          if is_space line.[!index] then incr index
          else if is_ident_start line.[!index] then begin
            let start = !index in
            while !index < length && is_ident_char line.[!index] do
              incr index
            done;
            add
              (String.sub line start (!index - start))
              (line_index + 1) (start + 1) Ident
          end
          else if
            line.[!index] = ':'
            && !index + 1 < length
            && line.[!index + 1] = ':'
          then begin
            add "::" (line_index + 1) (!index + 1) Punct;
            index := !index + 2
          end
          else if
            line.[!index] = '-'
            && !index + 1 < length
            && line.[!index + 1] = '>'
          then begin
            add "->" (line_index + 1) (!index + 1) Punct;
            index := !index + 2
          end
          else begin
            add
              (String.make 1 line.[!index])
              (line_index + 1) (!index + 1) Punct;
            incr index
          end
        done
      end)
    lines;
  Array.of_list (List.rev !tokens)

let rec nearest_named table node =
  match node.kind with
  | Block -> (
      match node.parent with
      | Some parent -> nearest_named table (Hashtbl.find table parent)
      | None -> node)
  | File | Namespace _ | Class _ | Function _ -> node

let rec collect_qualified words = function
  | [] -> words
  | token :: rest ->
      if token.token_kind = Ident then
        collect_qualified (words ^ token.t_text) rest
      else if token.t_text = "::" then collect_qualified (words ^ "::") rest
      else words

let namespace_name tokens =
  let rec walk = function
    | [] -> ""
    | token :: rest ->
        if token.t_text = "namespace" then collect_qualified "" rest
        else walk rest
  in
  walk tokens

let name_after words tokens =
  let rec walk = function
    | [] -> ""
    | token :: rest ->
        if List.mem token.t_text words then
          match
            List.find_opt (fun candidate -> candidate.token_kind = Ident) rest
          with
          | Some name -> name.t_text
          | None -> ""
        else walk rest
  in
  walk tokens

let function_name tokens =
  let rec walk previous = function
    | [] -> ""
    | token :: rest ->
        if token.t_text = "(" then
          match previous with
          | Some name when name.token_kind = Ident -> name.t_text
          | _ -> ""
        else walk (Some token) rest
  in
  walk None tokens

let classify table header parent_id =
  let parent = nearest_named table (Hashtbl.find table parent_id) in
  let tokens = List.map snd header in
  let has word = List.exists (fun token -> token.t_text = word) tokens in
  let function_header =
    has "("
    &&
    match List.rev tokens with
    | last :: _ ->
        List.exists (fun token -> token.t_text = "->") tokens
        || List.mem last.t_text
             [ ")"; "const"; "noexcept"; "override"; "final"; "&"; "&&" ]
    | [] -> false
  in
  if has "namespace" then Namespace (namespace_name tokens)
  else if has "class" || has "struct" || has "union" then
    Class (name_after [ "class"; "struct"; "union" ] tokens)
  else if
    function_header
    &&
    match parent.kind with
    | File | Namespace _ | Class _ -> true
    | Function _ | Block -> false
  then Function (function_name tokens)
  else Block

(* The name in a scope's own header is a declaration, not a use of an imported
   entity, even when the same identifier is imported elsewhere. *)
let declared_indices kind entries =
  let function_name_index entries =
    let rec walk previous = function
      | [] -> None
      | (index, token) :: rest ->
          if token.t_text = "(" then
            match previous with
            | Some (name_index, name) when name.token_kind = Ident ->
                Some name_index
            | _ -> None
          else walk (Some (index, token)) rest
    in
    walk None entries
  in
  let class_name_index entries =
    let rec after = function
      | [] -> None
      | (index, token) :: rest ->
          if token.token_kind = Ident then Some index else after rest
    in
    let rec walk = function
      | [] -> None
      | (_, token) :: rest ->
          if List.mem token.t_text [ "class"; "struct"; "union" ] then
            after rest
          else walk rest
    in
    walk entries
  in
  match kind with
  | Function _ -> (
      match function_name_index entries with
      | Some index -> [ index ]
      | None -> [])
  | Class _ -> (
      match class_name_index entries with Some index -> [ index ] | None -> [])
  | Namespace _ | File | Block -> []

let build_table tokens =
  let table = Hashtbl.create 64 in
  let next = ref 0 in
  let add kind parent =
    let id = !next in
    incr next;
    Hashtbl.add table id { id; kind; parent };
    id
  in
  let file = add File None in
  let stack = ref [ file ] in
  let header = ref [] in
  let declared = Hashtbl.create 16 in
  let scopes = Array.make (Array.length tokens) file in
  Array.iteri
    (fun index token ->
      let top = List.hd !stack in
      scopes.(index) <- top;
      match token.t_text with
      | "{" ->
          let entries = List.rev !header in
          let kind = classify table entries top in
          List.iter
            (fun name_index -> Hashtbl.replace declared name_index ())
            (declared_indices kind entries);
          let id = add kind (Some top) in
          stack := id :: !stack;
          header := []
      | "}" ->
          (match !stack with
          | _ :: rest when rest <> [] -> stack := rest
          | _ -> ());
          header := []
      | ";" -> header := []
      | _ -> header := (index, token) :: !header)
    tokens;
  (table, scopes, declared)

let using_prefix text =
  if String.starts_with ~prefix:"dreadstd::" text then
    Some ("dreadstd", String.sub text 10 (String.length text - 10))
  else if String.starts_with ~prefix:"dread::" text then
    Some ("dread", String.sub text 7 (String.length text - 7))
  else None

let find_word text word =
  let length = String.length text in
  let width = String.length word in
  let boundary index = index = 0 || not (is_ident_char text.[index - 1]) in
  let rec walk index =
    if index + width > length then None
    else if
      String.sub text index width = word
      && boundary index
      && (index + width = length || not (is_ident_char text.[index + width]))
    then Some index
    else walk (index + 1)
  in
  walk 0

let classify_line line =
  match find_word line "using" with
  | None -> None
  | Some start -> (
      let after =
        String.sub line (start + 5) (String.length line - start - 5)
      in
      let after = trim after in
      if starts_with_word after "namespace" then Some `UsingNamespace
      else
        let body =
          match find_sub after ";" 0 with
          | Some stop -> trim (String.sub after 0 stop)
          | None -> after
        in
        match using_prefix body with
        | None -> None
        | Some (prefix, qualified) ->
            let qualified = trim qualified in
            if valid_qualified qualified then
              Some (`Using (prefix, qualified, last_component qualified))
            else None)

let qualification line =
  let length = String.length line in
  let boundary index =
    index = 0 || not (is_ident_char line.[index - 1] || line.[index - 1] = ':')
  in
  let rec scan index =
    if index >= length then None
    else if
      index + 10 <= length
      && String.sub line index 10 = "dreadstd::"
      && boundary index
    then Some "dreadstd"
    else if
      index + 7 <= length
      && String.sub line index 7 = "dread::"
      && boundary index
    then Some "dread"
    else scan (index + 1)
  in
  scan 0

let strip_attributes text =
  let rec strip text =
    let text = trim text in
    if String.length text >= 2 && text.[0] = '[' && text.[1] = '[' then
      match find_sub text "]]" 2 with
      | Some stop ->
          strip (String.sub text (stop + 2) (String.length text - stop - 2))
      | None -> text
    else text
  in
  strip text

let is_namespace_opener line =
  let statement = trim line in
  starts_with_word statement "namespace"
  || starts_with_word statement "inline"
     &&
     let rest = trim (String.sub statement 6 (String.length statement - 6)) in
     starts_with_word rest "namespace"

let is_out_of_line line =
  let statement = strip_attributes line in
  if not (String.starts_with ~prefix:"auto " statement) then false
  else
    let rest = trim (String.sub statement 5 (String.length statement - 5)) in
    if
      not
        (String.starts_with ~prefix:"dreadstd::" rest
        || String.starts_with ~prefix:"dread::" rest)
    then false
    else
      match find_sub rest "(" 0 with
      | None -> false
      | Some paren ->
          let name = String.sub rest 0 paren in
          count_sub name "::" >= 2
          && (not (String.contains name '='))
          && not (String.contains name ' ')

let lowercase text = String.lowercase_ascii text

let describe table id =
  let node = Hashtbl.find table id in
  match node.kind with
  | File -> "file scope"
  | Namespace "" -> "the anonymous namespace"
  | Namespace name -> "namespace " ^ name
  | Class name -> "class " ^ name
  | Function name -> name ^ "()"
  | Block -> "a block"

let rec named_parent table node =
  match node.parent with
  | None -> None
  | Some parent -> (
      let candidate = Hashtbl.find table parent in
      match candidate.kind with
      | Block -> named_parent table candidate
      | File | Namespace _ | Class _ | Function _ -> Some candidate.id)

let rec ancestors table id =
  id
  ::
  (match named_parent table (Hashtbl.find table id) with
  | None -> []
  | Some parent -> ancestors table parent)

let meet table left right =
  let chain = ancestors table left in
  let other = ancestors table right in
  match List.find_opt (fun id -> List.mem id other) chain with
  | Some id -> id
  | None -> 0

(* A using-declaration in a class body is a member using-declaration, which may
   only name a base-class member. The narrowest legal scope for a name used in a
   class body is therefore the class's enclosing scope. *)
let rec declaration_scope table id =
  match (Hashtbl.find table id).kind with
  | Class _ -> (
      match named_parent table (Hashtbl.find table id) with
      | Some parent -> declaration_scope table parent
      | None -> id)
  | File | Namespace _ | Function _ | Block -> id

let analyse ~path ~text =
  let sanitized = sanitize text in
  let lines = Array.of_list (String.split_on_char '\n' sanitized) in
  let preprocessor = preprocessor_lines lines in
  let tokens = tokens_of lines preprocessor in
  let using_lines = Hashtbl.create 16 in
  let using_namespace_lines = Hashtbl.create 4 in
  Array.iteri
    (fun index line ->
      if not preprocessor.(index) then
        match classify_line line with
        | Some (`Using (prefix, qualified, name)) ->
            Hashtbl.replace using_lines (index + 1) (prefix, qualified, name)
        | Some `UsingNamespace ->
            Hashtbl.replace using_namespace_lines (index + 1) ()
        | None -> ())
    lines;
  let table, scopes, declared = build_table tokens in
  let using_token = Hashtbl.create 16 in
  Array.iteri
    (fun index token ->
      if token.t_text = "using" && Hashtbl.mem using_lines token.t_line then
        if not (Hashtbl.mem using_token token.t_line) then
          Hashtbl.replace using_token token.t_line
            (index, (nearest_named table (Hashtbl.find table scopes.(index))).id))
    tokens;
  let violations = ref [] in
  let report line reason =
    violations := { path; line; reason } :: !violations
  in
  (* A: a qualified name at a use site. *)
  Array.iteri
    (fun index line ->
      if
        (not preprocessor.(index))
        && (not (Hashtbl.mem using_lines (index + 1)))
        && (not (is_namespace_opener line))
        && not (is_out_of_line line)
      then
        match qualification line with
        | Some prefix -> report (index + 1) ("qualified use of " ^ prefix ^ "::")
        | None -> ())
    lines;
  (* B: a using-directive. *)
  Hashtbl.iter
    (fun line () -> report line "using namespace directive")
    using_namespace_lines;
  (* Declarations, in source order, for the ordering and scope checks. *)
  let declarations =
    Hashtbl.fold
      (fun line (prefix, qualified, name) found ->
        match Hashtbl.find_opt using_token line with
        | Some (token_index, scope) ->
            (line, token_index, prefix, qualified, name, scope) :: found
        | None -> found)
      using_lines []
    |> List.sort (fun (left, _, _, _, _, _) (right, _, _, _, _, _) ->
        compare left right)
  in
  (* Ordering: a run of using lines with only blank lines between is a block. *)
  let blocks = ref [] in
  let current = ref [] in
  let flush () =
    if !current <> [] then begin
      blocks := List.rev !current :: !blocks;
      current := []
    end
  in
  Array.iteri
    (fun index line ->
      match Hashtbl.find_opt using_lines (index + 1) with
      | Some (_, _, name) -> current := (index + 1, name) :: !current
      | None -> if trim line <> "" then flush ())
    lines;
  flush ();
  List.iter
    (fun block ->
      let rec order = function
        | (_first_line, first_name) :: ((second_line, second_name) :: _ as rest)
          ->
            if lowercase first_name > lowercase second_name then
              report second_line
                "using declarations are not sorted case-insensitively";
            order rest
        | _ -> ()
      in
      order block)
    !blocks;
  (* Each use of an imported name belongs to the innermost enclosing
     declaration of that name. A use no declaration encloses belongs to none. *)
  let declarations_by_name = Hashtbl.create 16 in
  let indexed =
    List.mapi (fun index declaration -> (index, declaration)) declarations
  in
  List.iter
    (fun (index, (line, token_index, _prefix, _qualified, name, scope)) ->
      let entry = (index, (line, tokens.(token_index).t_column), scope) in
      let existing =
        Option.value (Hashtbl.find_opt declarations_by_name name) ~default:[]
      in
      Hashtbl.replace declarations_by_name name (entry :: existing))
    indexed;
  let latest candidates position =
    let before = List.filter (fun (_, at, _) -> at <= position) candidates in
    match before with
    | [] -> None
    | first :: rest ->
        Some
          (List.fold_left
             (fun ((_, at, _) as best) ((_, candidate_at, _) as candidate) ->
               if candidate_at > at then candidate else best)
             first rest)
  in
  let resolve name scope position =
    let rec walk id =
      match Hashtbl.find_opt declarations_by_name name with
      | None -> None
      | Some candidates -> (
          let here =
            List.filter (fun (_, _, candidate) -> candidate = id) candidates
          in
          match latest here position with
          | Some declaration -> Some declaration
          | None -> (
              match named_parent table (Hashtbl.find table id) with
              | None -> None
              | Some parent -> walk parent))
    in
    walk scope
  in
  let occurrences = Hashtbl.create 16 in
  Array.iteri
    (fun index token ->
      if
        token.token_kind = Ident
        && (not (Hashtbl.mem using_lines token.t_line))
        && (not (Hashtbl.mem declared index))
        && (index = 0 || tokens.(index - 1).t_text <> "::")
        && Hashtbl.mem declarations_by_name token.t_text
      then begin
        let scope = nearest_named table (Hashtbl.find table scopes.(index)) in
        match resolve token.t_text scope.id (token.t_line, token.t_column) with
        | Some (declaration, _, _) ->
            let existing =
              Option.value
                (Hashtbl.find_opt occurrences declaration)
                ~default:[]
            in
            Hashtbl.replace occurrences declaration (scope.id :: existing)
        | None -> ()
      end)
    tokens;
  (* The first non-using, non-brace token of a scope is the start of its first
     declaration region. *)
  let first_content = Hashtbl.create 16 in
  Array.iteri
    (fun index token ->
      if
        token.t_text <> "{" && token.t_text <> "}"
        && not (Hashtbl.mem using_lines token.t_line)
      then begin
        let scope = nearest_named table (Hashtbl.find table scopes.(index)) in
        let position = (token.t_line, token.t_column) in
        match Hashtbl.find_opt first_content scope.id with
        | None -> Hashtbl.replace first_content scope.id position
        | Some existing when position < existing ->
            Hashtbl.replace first_content scope.id position
        | Some _ -> ()
      end)
    tokens;
  List.iter
    (fun (index, (line, token_index, _prefix, _qualified, name, scope)) ->
      match Hashtbl.find_opt occurrences index with
      | None -> ()
      | Some sites -> begin
          let innermost =
            match sites with
            | first :: rest -> List.fold_left (meet table) first rest
            | [] -> scope
          in
          let required = declaration_scope table innermost in
          if required <> scope then
            begin if List.mem scope (ancestors table required) then
              report line
                (Printf.sprintf
                   "using decl for %s is wider than needed, all uses are in %s"
                   name (describe table required))
            else
              report line
                (Printf.sprintf
                   "using decl for %s is narrower than its uses, needs %s" name
                   (describe table required))
            end
          else
            match Hashtbl.find_opt first_content scope with
            | Some position when position < (line, tokens.(token_index).t_column)
              ->
                report line
                  (Printf.sprintf "using decl for %s is not at the top of %s"
                     name (describe table scope))
            | _ -> ()
        end)
    indexed;
  List.rev !violations

let read_file path =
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

let skipped_directory name =
  name = "external" || name = ".git" || name = "node_modules"
  || String.starts_with ~prefix:"build" name

let is_directory path =
  match Unix.stat path with
  | stat -> stat.Unix.st_kind = Unix.S_DIR
  | exception Unix.Unix_error _ -> false

let collect_files root =
  let found = ref [] in
  let rec walk directory relative =
    match Sys.readdir directory with
    | entries ->
        Array.iter
          (fun name ->
            let path = Filename.concat directory name in
            let child = if relative = "" then name else relative ^ "/" ^ name in
            match Unix.lstat path with
            | stat when stat.Unix.st_kind = Unix.S_DIR ->
                if not (skipped_directory name) then walk path child
            | stat when stat.Unix.st_kind = Unix.S_REG ->
                if Filename.check_suffix name ".cpp" then
                  found := child :: !found
            | _ -> ()
            | exception Unix.Unix_error _ -> ())
          entries
    | exception Sys_error _ -> ()
  in
  List.iter
    (fun base ->
      let directory = Filename.concat root base in
      if is_directory directory then walk directory base)
    [ "dreadstd"; "dreados" ];
  List.sort String.compare !found

let scan_root ~root =
  List.concat_map
    (fun relative ->
      let text = read_file (Filename.concat root relative) in
      analyse ~path:relative ~text)
    (collect_files root)

let emit violations =
  let sorted =
    List.sort
      (fun left right ->
        let by_path = String.compare left.path right.path in
        if by_path <> 0 then by_path else compare left.line right.line)
      violations
  in
  List.iter
    (fun violation ->
      Printf.printf "%s:%d: %s\n" violation.path violation.line violation.reason)
    sorted;
  sorted

let command_in ~root arguments =
  ignore (Parsed.parse arguments { Parsed.booleans = []; valued = [] });
  let files = collect_files root in
  let violations =
    List.concat_map
      (fun relative ->
        let text = read_file (Filename.concat root relative) in
        analyse ~path:relative ~text)
      files
  in
  if violations = [] then begin
    Printf.printf "PASS  style: %d file(s), using declarations sorted\n"
      (List.length files);
    Error.to_int Error.Pass
  end
  else begin
    ignore (emit violations);
    Error.to_int Error.Fail
  end

let command arguments = command_in ~root:(Tree.root ()) arguments
