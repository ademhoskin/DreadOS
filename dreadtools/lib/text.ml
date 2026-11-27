let read_file path = In_channel.with_open_bin path In_channel.input_all

let find_sub text needle from =
  let text_length = String.length text in
  let needle_length = String.length needle in
  if from < 0 then invalid_arg "Text.find_sub"
  else if from > text_length then None
  else if needle_length = 0 then Some from
  else if from + needle_length > text_length then None
  else
    let first = needle.[0] in
    let rec matches position offset =
      offset = needle_length
      || text.[position + offset] = needle.[offset]
         && matches position (offset + 1)
    in
    let rec search index =
      match String.index_from_opt text index first with
      | None -> None
      | Some position ->
          if position + needle_length > text_length then None
          else if matches position 1 then Some position
          else search (position + 1)
    in
    search from

let contains text needle = Option.is_some (find_sub text needle 0)

let count_sub text needle =
  if needle = "" then 0
  else
    let rec walk index count =
      match find_sub text needle index with
      | None -> count
      | Some position -> walk (position + String.length needle) (count + 1)
    in
    walk 0 0

let replace_all text needle replacement =
  if needle = "" then text
  else begin
    let buffer = Buffer.create (String.length text) in
    let rec walk index =
      match find_sub text needle index with
      | None ->
          Buffer.add_substring buffer text index (String.length text - index)
      | Some position ->
          Buffer.add_substring buffer text index (position - index);
          Buffer.add_string buffer replacement;
          walk (position + String.length needle)
    in
    walk 0;
    Buffer.contents buffer
  end

let is_blank character = character = ' ' || character = '\t' || character = '\r'

let trim text =
  let length = String.length text in
  let first = ref 0 in
  while !first < length && is_blank text.[!first] do
    incr first
  done;
  let last = ref (length - 1) in
  while !last >= !first && is_blank text.[!last] do
    decr last
  done;
  String.sub text !first (!last - !first + 1)

let split_lines text = String.split_on_char '\n' text

let lines text =
  if text = "" then []
  else
    match List.rev (String.split_on_char '\n' text) with
    | "" :: rest -> List.rev rest
    | parts -> List.rev parts
