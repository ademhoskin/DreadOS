type spec = { booleans : string list; valued : string list }

type t = {
  flags : (string * string list) list;
  positionals : string list;
  remainder : string list;
}

let slot flags name values =
  match List.assoc_opt name !flags with
  | None -> flags := !flags @ [ (name, values) ]
  | Some _ ->
      flags :=
        List.map
          (fun (key, existing) ->
            if key = name then (key, existing @ values) else (key, existing))
          !flags

let parse argv spec =
  let argv = Array.of_list argv in
  let flags = ref [] in
  let positionals = ref [] in
  let remainder = ref [] in
  let index = ref 0 in
  let finished = ref false in
  while !index < Array.length argv && not !finished do
    let token = argv.(!index) in
    if token = "--" then begin
      remainder :=
        Array.to_list
          (Array.sub argv (!index + 1) (Array.length argv - !index - 1));
      finished := true
    end
    else if not (String.starts_with ~prefix:"--" token) then
      positionals := token :: !positionals
    else begin
      let body = String.sub token 2 (String.length token - 2) in
      let name, inline_value =
        match String.index_opt body '=' with
        | None -> (body, None)
        | Some equals ->
            ( String.sub body 0 equals,
              Some
                (String.sub body (equals + 1) (String.length body - equals - 1))
            )
      in
      if List.mem name spec.booleans then begin
        (match inline_value with
        | Some _ -> raise (Error.usage ("--" ^ name ^ " takes no value"))
        | None -> ());
        slot flags name [ "true" ]
      end
      else if not (List.mem name spec.valued) then
        raise (Error.usage ("unknown flag --" ^ name))
      else
        let chosen =
          match inline_value with
          | Some value -> value
          | None ->
              incr index;
              if !index >= Array.length argv then
                raise (Error.usage ("--" ^ name ^ " needs a value"));
              argv.(!index)
        in
        slot flags name [ chosen ]
    end;
    incr index
  done;
  {
    flags = !flags;
    positionals = List.rev !positionals;
    remainder = !remainder;
  }

let find parsed name = List.assoc_opt name parsed.flags
let has parsed name = Option.is_some (find parsed name)

let last values =
  match List.rev values with [] -> None | value :: _ -> Some value

let value parsed name fallback =
  match find parsed name with
  | None -> fallback
  | Some values -> Option.value (last values) ~default:fallback

let required parsed name =
  match find parsed name with
  | None -> raise (Error.usage ("--" ^ name ^ " is required"))
  | Some values -> (
      match last values with
      | None -> raise (Error.usage ("--" ^ name ^ " is required"))
      | Some value -> value)

let values parsed name = Option.value (find parsed name) ~default:[]
let is_digit character = character >= '0' && character <= '9'

let parse_int text =
  let length = String.length text in
  let start = if length > 0 && text.[0] = '-' then 1 else 0 in
  if start = length then None
  else
    let rec whole index =
      index = length || (is_digit text.[index] && whole (index + 1))
    in
    if not (whole start) then None else int_of_string_opt text

let int_value parsed name fallback =
  let text = value parsed name (string_of_int fallback) in
  match parse_int text with
  | Some parsed -> parsed
  | None -> raise (Error.usage ("--" ^ name ^ " is not an integer: " ^ text))

let double_value parsed name fallback =
  let text = value parsed name (string_of_float fallback) in
  match float_of_string_opt text with
  | Some parsed -> parsed
  | None -> raise (Error.usage ("--" ^ name ^ " is not a number: " ^ text))

let positionals parsed = parsed.positionals
let remainder parsed = parsed.remainder
