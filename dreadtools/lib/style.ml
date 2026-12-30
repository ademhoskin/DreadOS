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

type violation = {
  path : string;
  line : int;
  reason : string;
  header : bool; (* true when the finding's rule also applies to headers *)
}

let is_ident_start character =
  (character >= 'a' && character <= 'z')
  || (character >= 'A' && character <= 'Z')
  || character = '_'

let is_ident_char character =
  is_ident_start character || (character >= '0' && character <= '9')

let is_space character = character = ' ' || character = '\t' || character = '\r'

let starts_with_word text word =
  let width = String.length word in
  String.length text >= width
  && String.sub text 0 width = word
  && (String.length text = width || not (is_ident_char text.[width]))

let last_component text =
  match Text.find_sub text "::" 0 with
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
        Text.find_sub text closing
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
    let statement = Text.trim lines.(!index) in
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

(* Rule: every variable declaration is brace-initialized, so a `=` that
   copy-initializes a declarator is flagged. The scan is lexical; it looks
   backwards from each `=` for a declarator and skips the `=` forms that are
   not declarations.

   Still uncaught after the shapes below are handled:
   - a declarator past the first `=` of a multi-declarator statement when the
     earlier declarator carried no flagged `=` (`T a, b = c;`);
   - an array declarator whose dimension is a named constant or an
     expression, because an identifier inside the brackets reads as an
     indexed assignment (`int arr[N] = {};`);
   - a bitfield whose width is not a decimal literal (`u32 x : Bits = 1;`);
   - a declarator whose type follows a `)` that is not itself a declarator
     tail, such as one closing a control condition
     (`if (c) decltype(x) y = z;`);
   - a declarator hidden behind a macro expansion. *)
let copy_init_violations tokens =
  let count = Array.length tokens in
  let found = ref [] in
  let control_word text =
    List.mem text [ "if"; "for"; "while"; "switch"; "catch" ]
  in
  let control_stack = ref [] in
  let enum_depth = ref 0 in
  let enum_pending = ref false in
  let template_pending = ref false in
  let angle_depth = ref 0 in
  let poisoned = ref false in
  (* The index of the last `=` flagged as a declaration; a later declarator
     after a comma belongs to the same statement until ;, { or }. *)
  let last_decl_equal = ref (-1) in
  let is_digit_punct token =
    token.token_kind = Punct
    && String.length token.t_text = 1
    && token.t_text.[0] >= '0'
    && token.t_text.[0] <= '9'
  in
  let matching_paren close =
    let rec walk index depth =
      if index < 0 then None
      else
        match tokens.(index).t_text with
        | "(" when depth = 0 -> Some index
        | "(" -> walk (index - 1) (depth - 1)
        | ")" -> walk (index - 1) (depth + 1)
        | _ -> walk (index - 1) depth
    in
    walk (close - 1) 0
  in
  (* True when the `)` at [close] closes a declarator tail: either another
     declarator's `)` (a function pointer) or a type-like call that starts a
     statement (decltype). A control keyword or a member access before the
     matching `(` makes it an expression, not a declarator. *)
  let rec declarator_tail close =
    match matching_paren close with
    | Some open_paren when open_paren > 0 -> (
        let before = tokens.(open_paren - 1) in
        match before.t_text with
        | ")" -> declarator_tail (open_paren - 1)
        | text
          when control_word text || List.mem text [ "else"; "do"; "return" ] ->
            false
        | _ when before.token_kind = Ident ->
            let before_that =
              if open_paren >= 2 then tokens.(open_paren - 2).t_text else ""
            in
            List.mem before_that [ ""; ";"; "{"; "}" ]
        | _ -> false)
    | _ -> false
  in
  let matching_bracket close =
    let rec walk index depth =
      if index < 0 then None
      else
        match tokens.(index).t_text with
        | "[" when depth = 0 -> Some index
        | "[" -> walk (index - 1) (depth - 1)
        | "]" -> walk (index - 1) (depth + 1)
        | _ -> walk (index - 1) depth
    in
    walk (close - 1) 0
  in
  for i = 0 to count - 1 do
    let token = tokens.(i) in
    match token.t_text with
    | "(" ->
        let enclosing =
          match !control_stack with top :: _ -> top | [] -> false
        in
        let previous = if i > 0 then tokens.(i - 1).t_text else "" in
        control_stack := (enclosing || control_word previous) :: !control_stack;
        poisoned := false
    | ")" ->
        (match !control_stack with
        | _ :: rest -> control_stack := rest
        | [] -> ());
        poisoned := false
    | "{" ->
        if !enum_pending then begin
          enum_depth := !enum_depth + 1;
          enum_pending := false
        end;
        poisoned := false;
        template_pending := false;
        angle_depth := 0;
        last_decl_equal := -1
    | "}" ->
        if !enum_depth > 0 then enum_depth := !enum_depth - 1;
        poisoned := false;
        template_pending := false;
        angle_depth := 0;
        last_decl_equal := -1
    | ";" ->
        poisoned := false;
        template_pending := false;
        angle_depth := 0;
        enum_pending := false;
        last_decl_equal := -1
    | "<" when !template_pending || !angle_depth > 0 ->
        angle_depth := !angle_depth + 1
    | ">" when !angle_depth > 0 -> angle_depth := !angle_depth - 1
    | "enum" -> enum_pending := true
    | "template" -> template_pending := true
    | "using" | "concept" | "requires" | "return" | "else" | "do" | "namespace"
      ->
        poisoned := true
    | "=" when !angle_depth > 0 || !enum_depth > 0 -> ()
    | "=" when match !control_stack with top :: _ -> not top | [] -> false ->
        () (* a default argument or a call-argument assignment *)
    | "=" when i > 0 ->
        let previous = tokens.(i - 1) in
        let previous_text = previous.t_text in
        let next_text = if i + 1 < count then tokens.(i + 1).t_text else "" in
        let next_is_special =
          List.mem next_text [ "default"; "delete" ]
          || (i + 1 < count && is_digit_punct tokens.(i + 1))
        in
        if
          List.mem previous_text
            [
              "=";
              "<";
              ">";
              "!";
              "+";
              "-";
              "*";
              "/";
              "%";
              "&";
              "|";
              "^";
              "?";
              "operator";
            ]
        then ()
        else if is_digit_punct previous && not !poisoned then begin
          (* a bitfield width: digits back to the `:`, then name and type *)
          let rec skip_digits index =
            if index >= 0 && is_digit_punct tokens.(index) then
              skip_digits (index - 1)
            else index
          in
          let colon = skip_digits (i - 2) in
          if
            colon >= 2
            && tokens.(colon).t_text = ":"
            && tokens.(colon - 1).token_kind = Ident
            && tokens.(colon - 2).token_kind = Ident
          then begin
            found :=
              ( token.t_line,
                "copy-initialized declaration; use brace initialization" )
              :: !found;
            last_decl_equal := i
          end
        end
        else if
          previous.token_kind = Ident && (not !poisoned) && next_text <> "="
        then begin
          (* next_text <> "=" excludes the first half of ==, whose left side
             an && chain would otherwise read as a type *)
          let rec skip_derefs index =
            if index < 0 then None
            else if List.mem tokens.(index).t_text [ "*"; "&" ] then
              skip_derefs (index - 1)
            else Some index
          in
          let flag () =
            found :=
              ( token.t_line,
                "copy-initialized declaration; use brace initialization" )
              :: !found;
            last_decl_equal := i
          in
          match skip_derefs (i - 2) with
          | Some index ->
              let before = tokens.(index) in
              if
                (before.token_kind = Ident || before.t_text = ">")
                && before.t_text <> "::"
              then flag ()
              else if
                before.t_text = "," && !last_decl_equal >= 0
                && !last_decl_equal < index
              then
                (* a further declarator of the same statement *)
                flag ()
              else if before.t_text = ")" && not next_is_special then
                (* decltype-style: the name sits after a declarator tail;
                   `= 0`, `= default` and `= delete` keep their sign *)
                if declarator_tail index then flag ()
          | None -> ()
        end
        else if previous_text = "]" && not !poisoned then
          begin match matching_bracket (i - 1) with
          | Some bracket when bracket > 0 ->
              let rec qualifiers index =
                if index < 0 then false
                else
                  match tokens.(index).t_text with
                  | "&" | "const" -> qualifiers (index - 1)
                  | "auto" -> true
                  | _ -> false
              in
              let flag () =
                found :=
                  ( token.t_line,
                    "copy-initialized declaration; use brace initialization" )
                  :: !found;
                last_decl_equal := i
              in
              if qualifiers (bracket - 1) then
                (* a structured binding *)
                flag ()
              else begin
                (* an indexed assignment carries an expression, so an
                   identifier, inside the brackets *)
                let rec has_ident index =
                  index < i - 1
                  && (tokens.(index).token_kind = Ident || has_ident (index + 1))
                in
                if not (has_ident (bracket + 1)) then begin
                  (* a typed array declarator: a name or a previous
                     dimension sits before the bracket, and a type before
                     the name *)
                  let before_bracket = tokens.(bracket - 1) in
                  if
                    before_bracket.token_kind = Ident
                    && bracket >= 2
                    && tokens.(bracket - 2).token_kind = Ident
                    || before_bracket.t_text = "]"
                  then flag ()
                end
              end
          | _ -> ()
          end
        else if previous_text = ")" && (not !poisoned) && not next_is_special
        then
          (* a function-pointer declarator; `= 0`, `= default` and
             `= delete` keep their sign *)
          if declarator_tail (i - 1) then begin
            found :=
              ( token.t_line,
                "copy-initialized declaration; use brace initialization" )
              :: !found;
            last_decl_equal := i
          end
    | _ -> ()
  done;
  List.rev !found

let using_prefix text =
  let text =
    if String.starts_with ~prefix:"::" text then
      String.sub text 2 (String.length text - 2)
    else text
  in
  if String.starts_with ~prefix:"dreadstd::" text then
    Some ("dreadstd", String.sub text 10 (String.length text - 10))
  else if String.starts_with ~prefix:"dread::" text then
    Some ("dread", String.sub text 7 (String.length text - 7))
  else if String.starts_with ~prefix:"dreados::" text then
    Some ("dreados", String.sub text 9 (String.length text - 9))
  else if String.starts_with ~prefix:"dreadstd_test::" text then
    Some ("dreadstd_test", String.sub text 15 (String.length text - 15))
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
      let after = Text.trim after in
      if starts_with_word after "namespace" then Some `UsingNamespace
      else
        let body =
          match Text.find_sub after ";" 0 with
          | Some stop -> Text.trim (String.sub after 0 stop)
          | None -> after
        in
        match using_prefix body with
        | None -> None
        | Some (prefix, qualified) ->
            let qualified = Text.trim qualified in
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
    else if
      index + 9 <= length
      && String.sub line index 9 = "dreados::"
      && boundary index
    then Some "dreados"
    else scan (index + 1)
  in
  scan 0

let strip_attributes text =
  let rec strip text =
    let text = Text.trim text in
    if String.length text >= 2 && text.[0] = '[' && text.[1] = '[' then
      match Text.find_sub text "]]" 2 with
      | Some stop ->
          strip (String.sub text (stop + 2) (String.length text - stop - 2))
      | None -> text
    else text
  in
  strip text

let is_namespace_opener line =
  let statement = Text.trim line in
  starts_with_word statement "namespace"
  || starts_with_word statement "inline"
     &&
     let rest =
       Text.trim (String.sub statement 6 (String.length statement - 6))
     in
     starts_with_word rest "namespace"

let is_out_of_line line =
  let statement = strip_attributes line in
  if not (String.starts_with ~prefix:"auto " statement) then false
  else
    let rest =
      Text.trim (String.sub statement 5 (String.length statement - 5))
    in
    if
      not
        (String.starts_with ~prefix:"dreadstd::" rest
        || String.starts_with ~prefix:"dread::" rest
        || String.starts_with ~prefix:"dreados::" rest)
    then false
    else
      match Text.find_sub rest "(" 0 with
      | None -> false
      | Some paren ->
          let name = String.sub rest 0 paren in
          Text.count_sub name "::" >= 2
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

(* reinterpret_cast is the one cast with no type checking; a token stream hit
   outside the allowlist is a finding. The token must be the identifier
   followed by `<`, so a spelled-out mention in a name cannot match. *)
let reinterpret_violations tokens =
  let count = Array.length tokens in
  let found = ref [] in
  for i = 0 to count - 2 do
    if
      tokens.(i).t_text = "reinterpret_cast"
      && tokens.(i).token_kind = Ident
      && tokens.(i + 1).t_text = "<"
    then
      found :=
        ( tokens.(i).t_line,
          "reinterpret_cast outside the byte_cast or arch layer" )
        :: !found
  done;
  List.rev !found

(* reinterpret_cast is allowed only in the audited byte_cast header, the arch
   register/MMIO layer, and the test and benchmark trees. *)
let reinterpret_allowed path =
  String.starts_with ~prefix:"dreadstd/include/dreadstd/core/byte_cast.hpp" path
  || String.starts_with ~prefix:"dreados/kernel/arch/x86_64/" path
  || String.starts_with ~prefix:"dreadstd/tests/" path
  || String.starts_with ~prefix:"dreados/tests/" path
  || String.starts_with ~prefix:"dreadstd/bench/" path

(* A numeric literal carries its type, so a cast on one is noise: `T{literal}`
   performs the same conversion or is rejected as narrowing, which is the
   proof. The operand is read lexically after the `(`: an optional unary
   minus, then a digit followed by digit characters, digit separators and
   hexadecimal chunks up to the closing `)`. An identifier or an operator
   inside the operand makes it an expression and the cast stays. *)
let literal_cast_targets =
  [ "u8"; "u16"; "u32"; "u64"; "usize"; "i8"; "i16"; "i32"; "i64"; "isize" ]

let literal_cast_violations tokens =
  let count = Array.length tokens in
  let found = ref [] in
  let digit_punct index =
    let token = tokens.(index) in
    token.token_kind = Punct
    && String.length token.t_text = 1
    && token.t_text.[0] >= '0'
    && token.t_text.[0] <= '9'
  in
  let hex_chunk token =
    token.token_kind = Ident
    && String.for_all
         (fun character ->
           (character >= '0' && character <= '9')
           || (character >= 'a' && character <= 'f')
           || (character >= 'A' && character <= 'F')
           || character = 'x' || character = 'X' || character = 'u'
           || character = 'U' || character = 'l' || character = 'L')
         token.t_text
  in
  for i = 0 to count - 6 do
    if
      tokens.(i).t_text = "static_cast"
      && tokens.(i).token_kind = Ident
      && tokens.(i + 1).t_text = "<"
      && tokens.(i + 2).token_kind = Ident
      && List.mem tokens.(i + 2).t_text literal_cast_targets
      && tokens.(i + 3).t_text = ">"
      && tokens.(i + 4).t_text = "("
    then begin
      let open_index = i + 4 in
      let operand = ref (open_index + 1) in
      if !operand < count && tokens.(!operand).t_text = "-" then incr operand;
      if !operand < count && digit_punct !operand then begin
        let cursor = ref (!operand + 1) in
        while
          !cursor < count
          && (digit_punct !cursor
             || tokens.(!cursor).t_text = "'"
             || hex_chunk tokens.(!cursor))
        do
          incr cursor
        done;
        if !cursor < count && tokens.(!cursor).t_text = ")" then
          found :=
            ( tokens.(i).t_line,
              "cast on an integer literal; use T{...}, or narrow_cast for a"
              ^ " deliberate truncation" )
            :: !found
      end
    end
  done;
  List.rev !found

let analyse_prelude ~prelude ~path ~text =
  let sanitized = sanitize text in
  let lines = Array.of_list (Text.split_lines sanitized) in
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
  let report ?(header = false) line reason =
    violations := { path; line; reason; header } :: !violations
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
  (* A prelude name is already in scope unqualified; declaring it again with
     using in a translation unit is a redundant shadow of the prelude rule. *)
  if Filename.check_suffix path ".cpp" then
    List.iter
      (fun (line, _, _, _, name, _) ->
        if List.mem name prelude then
          report line
            (Printf.sprintf "using of prelude name %s; use it unqualified" name))
      declarations;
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
      | None -> if Text.trim line <> "" then flush ())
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
  List.iter
    (fun (line, reason) -> report ~header:true line reason)
    (copy_init_violations tokens);
  (* reinterpret_cast has no type checking; it is allowed only in the audited
     byte_cast header, the arch register layer, and the test and benchmark
     trees, and is a finding everywhere else. *)
  if not (reinterpret_allowed path) then
    List.iter
      (fun (line, reason) -> report ~header:true line reason)
      (reinterpret_violations tokens);
  List.iter
    (fun (line, reason) -> report ~header:true line reason)
    (literal_cast_violations tokens);
  List.rev !violations

let analyse_with_prelude ~prelude ~path ~text =
  analyse_prelude ~prelude ~path ~text

let analyse ~path ~text = analyse_prelude ~prelude:[] ~path ~text

let read_file path =
  try Text.read_file path
  with Sys_error _ -> raise (Error.usage ("cannot read " ^ path))

let prelude_relative = "dreadstd/include/dreadstd/prelude.hpp"

let prelude_names_of_text text =
  Text.lines text
  |> List.filter_map (fun line ->
      match classify_line line with
      | Some (`Using (_, _, name)) -> Some name
      | _ -> None)
  |> List.sort_uniq String.compare

let prelude_names ~root =
  let path = Filename.concat root prelude_relative in
  if Sys.file_exists path then
    try prelude_names_of_text (read_file path) with Error.Tool_error _ -> []
  else []

let skipped_directory name =
  name = "external" || name = "third_party" || name = ".git"
  || name = "node_modules"
  || name = "gen"
     (* generated by 'dread bootgen --write'; the table owns this file *)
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
                if
                  Filename.check_suffix name ".cpp"
                  || Filename.check_suffix name ".hpp"
                then found := child :: !found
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

(* The copy-initialization rule covers headers too; the using rules stay on
   the translation units, as specified. *)
let in_scope relative violation =
  Filename.check_suffix relative ".cpp" || violation.header

let scan_root ~root =
  let prelude = prelude_names ~root in
  List.concat_map
    (fun relative ->
      let text = read_file (Filename.concat root relative) in
      List.filter (in_scope relative)
        (analyse_with_prelude ~prelude ~path:relative ~text))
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
  let prelude = prelude_names ~root in
  let violations =
    List.concat_map
      (fun relative ->
        let text = read_file (Filename.concat root relative) in
        List.filter (in_scope relative)
          (analyse_with_prelude ~prelude ~path:relative ~text))
      files
  in
  if violations = [] then begin
    Printf.printf "PASS  style: %d file(s), declarations brace-initialized\n"
      (List.length files);
    Error.to_int Error.Pass
  end
  else begin
    ignore (emit violations);
    Error.to_int Error.Fail
  end

let command arguments = command_in ~root:(Tree.root ()) arguments
