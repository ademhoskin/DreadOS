(** Host half of a QEMU [-netdev socket] link. QEMU frames each Ethernet frame
    with a 4-byte big-endian length; one socket is full duplex, so writing
    injects into the guest and reading collects what the guest transmitted.

    The wire format is ported byte for byte: [HEADER] bytes of length, most
    significant first, then the frame. *)

val header : int
(** [4]. *)

val max_frame : int
(** [65536]; a longer frame is refused on both pack and poll. *)

type host_port = { host : string; port : int }

val parse_host_port : string -> (host_port, string) result
(** [host:port] split on the last colon. Errors name the whole argument for a
    missing colon or empty end, and say "bad port" for anything outside
    [1..65535]. *)

val pack_frame : bytes -> (bytes, string) result
(** Length-prefixed frame, or an error when longer than {!max_frame}. *)

val ethernet_frame :
  destination:bytes ->
  source:bytes ->
  ether_type:int ->
  payload:bytes ->
  size:int ->
  bytes
(** Destination and source are 6 bytes; the frame is zero-padded to [size] and
    never shorter than the header plus payload. *)

type frame_reader

val create_reader : unit -> frame_reader

val feed : frame_reader -> bytes -> unit
(** Adds bytes to the stream, compacting and growing the buffer. *)

val poll : frame_reader -> (bytes option, string) result
(** [Ok None] when no complete frame is buffered yet; [Ok (Some frame)] in
    stream order; [Error] when a length prefix exceeds {!max_frame}. *)

val command : string list -> int
(** [netsock inject|collect <flags>].

    A resolve failure says [cannot resolve host:port: no addresses] where the
    C++ prints [gai_strerror]'s text: OCaml's [Unix.getaddrinfo] reports an
    empty candidate list and discards the [getaddrinfo] error code. Connect,
    bind, accept-timeout and frame errors keep the C++ wording. A negative
    [--size] (cast to [size_t] by the C++) is refused by the allocation rather
    than reproduced; it is not a legal frame size. *)
