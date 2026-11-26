let header = 4
let max_frame = 65536
let connect_timeout_s = 5.0
let default_source = Bytes.of_string "\x02\x00\x00\x00\x00\x01"
let default_destination = Bytes.of_string "\x02\x00\x00\x00\x00\x02"

type host_port = { host : string; port : int }

let is_digit character = character >= '0' && character <= '9'

let parse_host_port value =
  match String.rindex_opt value ':' with
  | None -> Error ("expected host:port, got '" ^ value ^ "'")
  | Some colon when colon = 0 || colon + 1 = String.length value ->
      Error ("expected host:port, got '" ^ value ^ "'")
  | Some colon -> (
      let host = String.sub value 0 colon in
      let digits =
        String.sub value (colon + 1) (String.length value - colon - 1)
      in
      let start = if digits <> "" && digits.[0] = '-' then 1 else 0 in
      let shaped =
        start < String.length digits
        && String.for_all is_digit
             (String.sub digits start (String.length digits - start))
      in
      if not shaped then Error ("bad port in '" ^ value ^ "'")
      else
        match Int64.of_string_opt digits with
        | Some port
          when Int64.compare port 1L >= 0 && Int64.compare port 65535L <= 0 ->
            Ok { host; port = Int64.to_int port }
        | _ -> Error ("bad port in '" ^ value ^ "'"))

let pack_frame payload =
  let length = Bytes.length payload in
  if length > max_frame then
    Error (Printf.sprintf "frame length %d exceeds %d" length max_frame)
  else begin
    let packed = Bytes.create (header + length) in
    Bytes.set packed 0 (Char.chr ((length lsr 24) land 0xff));
    Bytes.set packed 1 (Char.chr ((length lsr 16) land 0xff));
    Bytes.set packed 2 (Char.chr ((length lsr 8) land 0xff));
    Bytes.set packed 3 (Char.chr (length land 0xff));
    Bytes.blit payload 0 packed header length;
    Ok packed
  end

let ethernet_frame ~destination ~source ~ether_type ~payload ~size =
  let length = max (14 + Bytes.length payload) size in
  let frame = Bytes.make length '\000' in
  Bytes.blit destination 0 frame 0 6;
  Bytes.blit source 0 frame 6 6;
  Bytes.set frame 12 (Char.chr ((ether_type lsr 8) land 0xff));
  Bytes.set frame 13 (Char.chr (ether_type land 0xff));
  Bytes.blit payload 0 frame 14 (Bytes.length payload);
  frame

type frame_reader = {
  mutable buffer : bytes;
  mutable start : int;
  mutable end_ : int;
}

let create_reader () = { buffer = Bytes.empty; start = 0; end_ = 0 }

let feed reader data =
  let length = Bytes.length data in
  if reader.start = reader.end_ then begin
    reader.start <- 0;
    reader.end_ <- 0
  end;
  if reader.end_ + length > Bytes.length reader.buffer then begin
    if reader.start > 0 then begin
      Bytes.blit reader.buffer reader.start reader.buffer 0
        (reader.end_ - reader.start);
      reader.end_ <- reader.end_ - reader.start;
      reader.start <- 0
    end;
    if reader.end_ + length > Bytes.length reader.buffer then begin
      let grown = Bytes.create (reader.end_ + length) in
      Bytes.blit reader.buffer 0 grown 0 reader.end_;
      reader.buffer <- grown
    end
  end;
  Bytes.blit data 0 reader.buffer reader.end_ length;
  reader.end_ <- reader.end_ + length

let poll reader =
  if reader.end_ - reader.start < header then Ok None
  else begin
    let byte index =
      Char.code (Bytes.get reader.buffer (reader.start + index))
    in
    let length =
      (byte 0 lsl 24) lor (byte 1 lsl 16) lor (byte 2 lsl 8) lor byte 3
    in
    if length > max_frame then
      Error (Printf.sprintf "frame length %d exceeds %d" length max_frame)
    else if reader.end_ - reader.start < header + length then Ok None
    else begin
      let frame = Bytes.sub reader.buffer (reader.start + header) length in
      reader.start <- reader.start + header + length;
      if reader.start = reader.end_ then begin
        reader.start <- 0;
        reader.end_ <- 0
      end;
      Ok (Some frame)
    end
  end

let resolve endpoint passive =
  let options =
    if passive then [ Unix.AI_PASSIVE; Unix.AI_SOCKTYPE Unix.SOCK_STREAM ]
    else [ Unix.AI_SOCKTYPE Unix.SOCK_STREAM ]
  in
  let node = if passive then "" else endpoint.host in
  match Unix.getaddrinfo node (string_of_int endpoint.port) options with
  | addresses -> Ok addresses
  | exception Unix.Unix_error (error, _, _) ->
      Error
        ("cannot resolve " ^ endpoint.host ^ ":"
        ^ string_of_int endpoint.port
        ^ ": " ^ Unix.error_message error)

let set_timeout socket seconds =
  (try Unix.setsockopt_float socket Unix.SO_RCVTIMEO seconds
   with Unix.Unix_error _ -> ());
  try Unix.setsockopt_float socket Unix.SO_SNDTIMEO seconds
  with Unix.Unix_error _ -> ()

let connect_to endpoint =
  match resolve endpoint false with
  | Error message -> Error message
  | Ok [] ->
      Error
        ("cannot resolve " ^ endpoint.host ^ ":"
        ^ string_of_int endpoint.port
        ^ ": no addresses")
  | Ok addresses ->
      let last = ref None in
      let rec attempt = function
        | [] -> (
            match !last with
            | Some message ->
                Error
                  ("cannot connect to " ^ endpoint.host ^ ":"
                  ^ string_of_int endpoint.port
                  ^ ": " ^ message)
            | None ->
                Error
                  ("cannot connect to " ^ endpoint.host ^ ":"
                  ^ string_of_int endpoint.port))
        | address :: rest -> (
            match
              Unix.socket address.Unix.ai_family address.Unix.ai_socktype
                address.Unix.ai_protocol
            with
            | exception Unix.Unix_error (error, _, _) ->
                last := Some (Unix.error_message error);
                attempt rest
            | socket -> (
                match Unix.connect socket address.Unix.ai_addr with
                | () -> Ok socket
                | exception Unix.Unix_error (error, _, _) ->
                    last := Some (Unix.error_message error);
                    (try Unix.close socket with Unix.Unix_error _ -> ());
                    attempt rest))
      in
      attempt addresses

let send_all socket bytes =
  let total = Bytes.length bytes in
  let rec loop sent =
    if sent >= total then Ok ()
    else
      match Unix.write socket bytes sent (total - sent) with
      | 0 -> Error "short write"
      | written -> loop (sent + written)
      | exception Unix.Unix_error (error, _, _) ->
          Error (Unix.error_message error)
  in
  loop 0

let inject argv =
  let parsed =
    Parsed.parse argv
      { Parsed.booleans = []; valued = [ "connect"; "frames"; "size" ] }
  in
  let endpoint =
    match parse_host_port (Parsed.required parsed "connect") with
    | Ok endpoint -> endpoint
    | Error message -> raise (Error.usage message)
  in
  let frames = Parsed.int_value parsed "frames" 1 in
  let size = Parsed.int_value parsed "size" 64 in
  let frame =
    ethernet_frame ~destination:default_destination ~source:default_source
      ~ether_type:0x0800 ~payload:Bytes.empty ~size
  in
  let packed =
    match pack_frame frame with
    | Ok packed -> packed
    | Error message -> raise (Error.fail message)
  in
  let socket =
    match connect_to endpoint with
    | Ok socket -> socket
    | Error message -> raise (Error.usage message)
  in
  set_timeout socket connect_timeout_s;
  let failure = ref None in
  let index = ref 0 in
  while !index < frames && !failure = None do
    (match send_all socket packed with
    | Ok () -> ()
    | Error message -> failure := Some message);
    incr index
  done;
  (try Unix.close socket with Unix.Unix_error _ -> ());
  (match !failure with
  | Some message -> raise (Error.usage ("inject failed: " ^ message))
  | None -> ());
  Printf.printf "PASS  netsock inject: %d frame(s) of %d bytes\n" frames
    (Bytes.length frame);
  Error.to_int Error.Pass

let listen_on endpoint =
  match resolve endpoint true with
  | Error message -> Error message
  | Ok [] ->
      Error
        ("cannot listen on " ^ endpoint.host ^ ":"
        ^ string_of_int endpoint.port
        ^ ": no addresses")
  | Ok addresses ->
      let last = ref None in
      let rec attempt = function
        | [] -> (
            match !last with
            | Some message ->
                Error
                  ("cannot listen on " ^ endpoint.host ^ ":"
                  ^ string_of_int endpoint.port
                  ^ ": " ^ message)
            | None ->
                Error
                  ("cannot listen on " ^ endpoint.host ^ ":"
                  ^ string_of_int endpoint.port))
        | address :: rest -> (
            match
              Unix.socket address.Unix.ai_family address.Unix.ai_socktype
                address.Unix.ai_protocol
            with
            | exception Unix.Unix_error (error, _, _) ->
                last := Some (Unix.error_message error);
                attempt rest
            | socket -> (
                try
                  Unix.setsockopt socket Unix.SO_REUSEADDR true;
                  Unix.bind socket address.Unix.ai_addr;
                  Unix.listen socket 1;
                  Ok socket
                with Unix.Unix_error (error, _, _) ->
                  last := Some (Unix.error_message error);
                  (try Unix.close socket with Unix.Unix_error _ -> ());
                  attempt rest))
      in
      attempt addresses

let collect argv =
  let parsed =
    Parsed.parse argv
      {
        Parsed.booleans = [];
        valued = [ "listen"; "frames"; "out"; "timeout" ];
      }
  in
  let endpoint =
    match parse_host_port (Parsed.required parsed "listen") with
    | Ok endpoint -> endpoint
    | Error message -> raise (Error.usage message)
  in
  let expected = Parsed.int_value parsed "frames" 1 in
  let out = Parsed.required parsed "out" in
  let timeout_s = Parsed.double_value parsed "timeout" 30.0 in
  let server =
    match listen_on endpoint with
    | Ok socket -> socket
    | Error message -> raise (Error.usage message)
  in
  let budget_s =
    Int64.to_float (Int64.of_float (timeout_s *. 1000.0)) /. 1000.0
  in
  set_timeout server budget_s;
  let client =
    match Unix.accept server with
    | socket, _ -> socket
    | exception Unix.Unix_error (error, _, _) ->
        (try Unix.close server with Unix.Unix_error _ -> ());
        raise (Error.usage ("accept timed out: " ^ Unix.error_message error))
  in
  set_timeout client budget_s;
  let reader = create_reader () in
  let received = ref [] in
  let chunk = Bytes.create 65536 in
  let finished = ref false in
  while (not !finished) && List.length !received < expected do
    match poll reader with
    | Error message ->
        finished := true;
        (try Unix.close client with Unix.Unix_error _ -> ());
        (try Unix.close server with Unix.Unix_error _ -> ());
        raise (Error.fail message)
    | Ok (Some frame) -> received := frame :: !received
    | Ok None -> (
        match Unix.recv client chunk 0 (Bytes.length chunk) [] with
        | 0 -> finished := true
        | count -> feed reader (Bytes.sub chunk 0 count)
        | exception Unix.Unix_error _ -> finished := true)
  done;
  (try Unix.close client with Unix.Unix_error _ -> ());
  (try Unix.close server with Unix.Unix_error _ -> ());
  let joined = Buffer.create 4096 in
  List.iter
    (fun frame ->
      match pack_frame frame with
      | Ok packed -> Buffer.add_bytes joined packed
      | Error message -> raise (Error.fail message))
    (List.rev !received);
  let contents = Buffer.contents joined in
  (match open_out_bin out with
  | channel ->
      Fun.protect
        ~finally:(fun () -> close_out_noerr channel)
        (fun () -> output_string channel contents)
  | exception Sys_error _ -> raise (Error.usage ("cannot write " ^ out)));
  let count = List.length !received in
  if count < expected then
    raise
      (Error.fail (Printf.sprintf "collected %d of %d frame(s)" count expected));
  Printf.printf "PASS  netsock collect: %d frame(s)\n" count;
  Error.to_int Error.Pass

let command argv =
  match argv with
  | [] -> raise (Error.usage "netsock needs `inject` or `collect`")
  | subcommand :: rest ->
      if subcommand = "inject" then inject rest
      else if subcommand = "collect" then collect rest
      else raise (Error.usage ("netsock: unknown subcommand " ^ subcommand))
