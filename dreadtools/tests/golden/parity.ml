(* Parity harness for the four ported command modules.

   It has three tiers:
   - library-level fixtures: synthetic serial logs and status tables prove the
     marker cursor, marker prefix and exit-status decode without a kernel;
   - process-level fixtures: the built OCaml binary is compared byte for byte
     (stdout, stderr, exit) with the frozen C++ captures in golden/;
   - loopback and fake-QEMU cases: netsock inject/collect and Qemu.execute run
     against real sockets and a synthetic process, because those paths cannot
     be proven by reading the code. *)

let failures = ref 0

let fail name detail =
  incr failures;
  if detail = "" then Printf.eprintf "FAIL  %s\n" name
  else Printf.eprintf "FAIL  %s: %s\n" name detail

let check name condition = if not condition then fail name ""

let check_text name expected actual =
  if expected <> actual then
    fail name (Printf.sprintf "expected %S, got %S" expected actual)

let contains text needle =
  let length = String.length text and width = String.length needle in
  let rec walk index =
    index + width <= length
    && (String.sub text index width = needle || walk (index + 1))
  in
  walk 0

let check_contains name text needle =
  if not (contains text needle) then
    fail name (Printf.sprintf "missing %S in %S" needle text)

let read_file path =
  let channel = open_in_bin path in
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

let current_dir = Sys.getcwd ()
let fixture relative = read_file (Filename.concat current_dir relative)

let find_sub text needle from =
  let length = String.length text and width = String.length needle in
  let rec walk index =
    if index + width > length then None
    else if String.sub text index width = needle then Some index
    else walk (index + 1)
  in
  walk from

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

let normalise_roots text = replace_all text (Tree.root ()) "<root>"

let read_all descriptor =
  let buffer = Buffer.create 4096 in
  let chunk = Bytes.create 4096 in
  let rec loop () =
    match Unix.read descriptor chunk 0 (Bytes.length chunk) with
    | 0 -> ()
    | count ->
        Buffer.add_subbytes buffer chunk 0 count;
        loop ()
    | exception Unix.Unix_error (Unix.EINTR, _, _) -> loop ()
  in
  loop ();
  Buffer.contents buffer

let rec waitpid pid =
  match Unix.waitpid [] pid with
  | _, status -> status
  | exception Unix.Unix_error (Unix.EINTR, _, _) -> waitpid pid

let status_code = function
  | Unix.WEXITED code -> code
  | Unix.WSIGNALED signal -> 128 + signal
  | Unix.WSTOPPED _ -> -1

let run_program program arguments =
  let out_read, out_write = Unix.pipe () in
  let err_read, err_write = Unix.pipe () in
  match Unix.fork () with
  | 0 ->
      Unix.close out_read;
      Unix.close err_read;
      Unix.dup2 out_write Unix.stdout;
      Unix.dup2 err_write Unix.stderr;
      Unix.close out_write;
      Unix.close err_write;
      (try ignore (Unix.execv program (Array.of_list (program :: arguments)))
       with Unix.Unix_error _ -> ());
      Unix._exit 127
  | pid ->
      Unix.close out_write;
      Unix.close err_write;
      let out = read_all out_read in
      let err = read_all err_read in
      Unix.close out_read;
      Unix.close err_read;
      (status_code (waitpid pid), out, err)

let tool_error thunk =
  match thunk () with
  | exception Error.Tool_error (code, message) -> Some (code, message)
  | _ -> None

let check_tool_error name expected test = function
  | Some (code, message) ->
      if code = expected then test message
      else fail name ("unexpected exit code: " ^ message)
  | None -> fail name "expected a Tool_error"

let write_all descriptor bytes =
  let total = Bytes.length bytes in
  let rec loop sent =
    if sent < total then
      match Unix.write descriptor bytes sent (total - sent) with
      | 0 -> ()
      | written -> loop (sent + written)
  in
  loop 0

let temp_path label =
  let path = Filename.temp_file ("dread-" ^ label) "" in
  Sys.remove path;
  path

let write_script name =
  let path = Filename.temp_file ("dread-" ^ name) ".sh" in
  let channel = open_out_bin path in
  Fun.protect
    ~finally:(fun () -> close_out_noerr channel)
    (fun () -> output_string channel (fixture ("synthetic/" ^ name ^ ".sh")));
  Unix.chmod path 0o755;
  path

(* ------------------------------------------------------------------ *)
(* CLI fixtures: stdout, stderr and exit code against the C++ captures. *)

let cli_cases =
  [
    ("dynamic/qemu_noargs", [ "qemu" ]);
    ("dynamic/qemu_missing_value", [ "qemu"; "--iso" ]);
    ("dynamic/qemu_bad_flag", [ "qemu"; "--bogus" ]);
    ("dynamic/qemu_missing_iso", [ "qemu"; "--iso"; "/nonexistent.iso" ]);
    ("dynamic/qemu_bad_smp", [ "qemu"; "--iso"; "a"; "--smp"; "x" ]);
    ("dynamic/qemu_bad_exit_code", [ "qemu"; "--exit-code"; "x"; "--iso"; "a" ]);
    ( "dynamic/qemu_any_exit_ignores_bad_exit_code",
      [ "qemu"; "--any-exit"; "--exit-code"; "x"; "--iso"; "/nope" ] );
    ("dynamic/qemu_bad_timeout", [ "qemu"; "--iso"; "/nope"; "--timeout"; "x" ]);
    ("dynamic/bench_noargs", [ "bench" ]);
    ("dynamic/bench_bad_gate", [ "bench"; "--gate"; "nope" ]);
    ( "dynamic/bench_missing_iso",
      [ "bench"; "--gate"; "shape"; "--iso"; "/nope" ] );
    ("dynamic/netsock_noargs", [ "netsock" ]);
    ("dynamic/netsock_unknown_subcommand", [ "netsock"; "foo" ]);
    ("dynamic/netsock_inject_noargs", [ "netsock"; "inject" ]);
    ("dynamic/netsock_bad_endpoint", [ "netsock"; "inject"; "--connect"; "bad" ]);
    ("dynamic/netsock_bad_port", [ "netsock"; "inject"; "--connect"; "host:0" ]);
    ( "dynamic/netsock_refused",
      [ "netsock"; "inject"; "--connect"; "127.0.0.1:1" ] );
  ]

let check_cli binary (name, arguments) =
  let expected_out = normalise_roots (fixture (name ^ ".stdout")) in
  let expected_err = normalise_roots (fixture (name ^ ".stderr")) in
  let expected_exit = int_of_string (String.trim (fixture (name ^ ".exit"))) in
  let status, out, err = run_program binary arguments in
  check_text (name ^ " stdout") expected_out (normalise_roots out);
  check_text (name ^ " stderr") expected_err (normalise_roots err);
  if status <> expected_exit then
    fail (name ^ " exit")
      (Printf.sprintf "expected %d, got %d" expected_exit status)

(* ------------------------------------------------------------------ *)
(* Marker cursor, marker prefix and exit-status decode. *)

let ordered_markers =
  {
    Qemu.m_expects = [ "dread: boot ok"; "dread: test smoke ok" ];
    m_forbids = [];
  }

let check_markers_from_fixture name expected =
  let text = fixture ("synthetic/" ^ name) in
  check_text ("markers " ^ name)
    (String.concat " | " expected)
    (String.concat " | " (Qemu.check_markers text ordered_markers))

let check_marker_library () =
  check_markers_from_fixture "serial_ordered.txt" [];
  check_markers_from_fixture "serial_out_of_order.txt"
    [ "marker 'dread: test smoke ok' present but out of order" ];
  check_markers_from_fixture "serial_missing.txt"
    [ "missing marker 'dread: test smoke ok'" ];
  (let text = fixture "synthetic/serial_forbidden.txt" in
   let markers = { ordered_markers with Qemu.m_forbids = [ "panic" ] } in
   check_text "markers forbidden" "forbidden marker 'panic' present"
     (String.concat " | " (Qemu.check_markers text markers)));
  (* Cursor, not membership: [B] before [A] is out of order even though both
     are present. *)
  check_text "markers cursor" "marker 'dread: boot ok' present but out of order"
    (String.concat " | "
       (Qemu.check_markers "dread: boot ok\ndread: test smoke ok\n"
          {
            ordered_markers with
            Qemu.m_expects =
              [ "dread: boot ok"; "dread: test smoke ok"; "dread: boot ok" ];
          }));
  check_text "markers empty expects" ""
    (String.concat " | "
       (Qemu.check_markers "anything" { Qemu.m_expects = []; m_forbids = [] }))

let check_exit_decode () =
  let cases =
    [
      (0, None);
      (-1, None);
      (1, Some 0);
      (2, None);
      (3, Some 1);
      (5, Some 2);
      (130, None);
      (255, Some 127);
      (257, Some 128);
    ]
  in
  List.iter
    (fun (status, expected) ->
      check
        (Printf.sprintf "decode %d" status)
        (Qemu.decode_exit_status status = expected))
    cases

let check_tail () =
  check_text "tail last two with newline" "c\n" (Qemu.tail "a\nb\nc\n" 2);
  check_text "tail last two" "b\nc" (Qemu.tail "a\nb\nc" 2);
  check_text "tail empty" "" (Qemu.tail "" 3);
  check_text "tail short" "only" (Qemu.tail "only" 5);
  check_text "tail zero" "" (Qemu.tail "a\nb\n" 0)

(* ------------------------------------------------------------------ *)
(* Bench summary: the kind is a prefix with a trailing space. *)

let check_bench_summary () =
  let text = fixture "synthetic/bench_shape.txt" in
  (match Bench.parse_summary text Bench.Shape with
  | Error message -> fail "bench summary" ("unexpected error: " ^ message)
  | Ok summary ->
      check "bench summary last line wins"
        (List.assoc_opt "packets" summary = Some "9999");
      check "bench summary shape prefix" (List.assoc_opt "alloc" summary = None));
  (match Bench.parse_summary text Bench.Uapi with
  | Error _ -> ()
  | Ok _ -> fail "bench summary uapi prefix" "matched a shape line");
  (match
     Bench.parse_summary
       (fixture "synthetic/bench_shapely_only.txt")
       Bench.Shape
   with
  | Error message ->
      check_text "bench summary shapely rejected"
        "no summary line 'dread: shape ...' in the serial log" message
  | Ok _ -> fail "bench summary shapely rejected" "accepted a longer word");
  (match Bench.parse_summary "xx dread: shape packets=1" Bench.Shape with
  | Error _ -> ()
  | Ok _ -> fail "bench summary line anchored" "matched mid-line");
  check_text "bench marker prefix" ""
    (String.concat " | "
       (Qemu.check_markers text
          {
            Qemu.m_expects = [ "dread: boot ok"; "dread: shape " ];
            m_forbids = [];
          }));
  (match
     Qemu.check_markers
       (fixture "synthetic/bench_shapely_only.txt")
       {
         Qemu.m_expects = [ "dread: boot ok"; "dread: shape " ];
         m_forbids = [];
       }
   with
  | [ "missing marker 'dread: shape '" ] -> ()
  | problems -> fail "bench shapely marker" (String.concat " | " problems));
  (match Bench.number [ ("x", "12") ] "x" with
  | Ok value -> check "bench number" (Int64.equal value 12L)
  | Error message -> fail "bench number" message);
  check "bench number rejects hex" (Bench.parse_integer "0x10" = None);
  check "bench number rejects plus" (Bench.parse_integer "+1" = None);
  check "bench number rejects empty" (Bench.parse_integer "" = None);
  check "bench number negative" (Bench.parse_integer "-7" = Some (-7L))

let check_bench_budgets () =
  let datapath =
    [
      ("packets", "10");
      ("allocs_per_packet", "0");
      ("copies_per_packet", "0");
      ("doorbells", "5");
      ("cycles_per_packet", "100");
    ]
  in
  let budgets =
    [
      ("shape_packets", 10L);
      ("allocations_per_packet", 0L);
      ("copies_per_packet", 0L);
      ("doorbells_max_per_burst", 2L);
      ("shape_cycles_per_packet", 0L);
      ("uapi_syscalls_per_packet", 0L);
    ]
  in
  let datapath_problems summary budget uapi =
    match Bench.datapath_problems summary budget uapi with
    | Ok problems -> problems
    | Error message -> [ "error: " ^ message ]
  in
  check "bench datapath pass" (datapath_problems datapath budgets false = []);
  check_text "bench datapath doorbells" "doorbells 6 > ceil(packets/2) = 5"
    (String.concat " | "
       (datapath_problems
          (("doorbells", "6") :: List.remove_assoc "doorbells" datapath)
          budgets false));
  check_text "bench datapath packets" "packets 9 != 10"
    (String.concat " | "
       (datapath_problems
          (("packets", "9") :: List.remove_assoc "packets" datapath)
          budgets false));
  check_text "bench datapath uapi" "syscalls/packet 1 != 0"
    (String.concat " | "
       (datapath_problems
          (("syscalls_per_packet", "1") :: datapath)
          budgets true));
  check_text "bench datapath cycles" "cycles/packet 100 > shape budget 50"
    (String.concat " | "
       (datapath_problems datapath
          (("shape_cycles_per_packet", 50L) :: budgets)
          false));
  let latency = [ ("wakeup_p999_us", "11"); ("wakeup_max_us", "5") ] in
  check_text "bench latency budget" "wakeup_p999_us 11 > budget 10"
    (match Bench.latency_problems latency [ ("rt_wakeup_p999_us", 10L) ] with
    | Ok problems -> String.concat " | " problems
    | Error message -> "error: " ^ message);
  check_text "bench throughput" "packets 0 <= 0 | pps 'abc' is not a number"
    (match Bench.throughput_problems [ ("packets", "0"); ("pps", "abc") ] with
    | Ok problems -> String.concat " | " problems
    | Error message -> "error: " ^ message);
  check_text "bench throughput pps missing"
    "summary has no 'pps' (wall-clock throughput)"
    (match Bench.throughput_problems [ ("packets", "1") ] with
    | Ok problems -> String.concat " | " problems
    | Error message -> "error: " ^ message);
  check_text "bench number non-integer" "summary 'x' is not an integer: 1.5"
    (match Bench.number [ ("x", "1.5") ] "x" with
    | Ok _ -> "accepted"
    | Error message -> message)

(* ------------------------------------------------------------------ *)
(* Netsock wire format. *)

let bytes_text bytes = Bytes.to_string bytes

let check_netsock_pure () =
  (match Netsock.parse_host_port "127.0.0.1:80" with
  | Ok endpoint ->
      check_text "hostport host" "127.0.0.1" endpoint.Netsock.host;
      check "hostport port" (endpoint.Netsock.port = 80)
  | Error message -> fail "hostport valid" message);
  (match Netsock.parse_host_port "host:65535" with
  | Ok endpoint -> check "hostport max" (endpoint.Netsock.port = 65535)
  | Error message -> fail "hostport max" message);
  let rejected value expected =
    match Netsock.parse_host_port value with
    | Ok _ -> fail ("hostport " ^ value) "accepted"
    | Error message -> check_text ("hostport " ^ value) expected message
  in
  rejected "bad" "expected host:port, got 'bad'";
  rejected ":80" "expected host:port, got ':80'";
  rejected "host:" "expected host:port, got 'host:'";
  rejected "host:0" "bad port in 'host:0'";
  rejected "host:65536" "bad port in 'host:65536'";
  rejected "host:+1" "bad port in 'host:+1'";
  (match Netsock.pack_frame (Bytes.of_string "abc") with
  | Ok packed ->
      check_text "pack frame" "\x00\x00\x00\x03abc" (bytes_text packed)
  | Error message -> fail "pack frame" message);
  (match Netsock.pack_frame Bytes.empty with
  | Ok packed -> check_text "pack empty" "\x00\x00\x00\x00" (bytes_text packed)
  | Error message -> fail "pack empty" message);
  (match Netsock.pack_frame (Bytes.make 0x0102 'x') with
  | Ok packed ->
      check_text "pack big-endian" "\x00\x00\x01\x02"
        (String.sub (bytes_text packed) 0 4)
  | Error message -> fail "pack big-endian" message);
  (match Netsock.pack_frame (Bytes.make (Netsock.max_frame + 1) 'x') with
  | Ok _ -> fail "pack oversized" "accepted"
  | Error message ->
      check_text "pack oversized" "frame length 65537 exceeds 65536" message);
  let frame =
    Netsock.ethernet_frame
      ~destination:(Bytes.of_string "\x02\x00\x00\x00\x00\x02")
      ~source:(Bytes.of_string "\x02\x00\x00\x00\x00\x01")
      ~ether_type:0x0800 ~payload:(Bytes.of_string "hi") ~size:20
  in
  check "ethernet length" (Bytes.length frame = 20);
  check_text "ethernet header"
    "\x02\x00\x00\x00\x00\x02\x02\x00\x00\x00\x00\x01\x08\x00hi"
    (String.sub (bytes_text frame) 0 16);
  check "ethernet padding"
    (String.for_all
       (fun character -> character = '\000')
       (String.sub (bytes_text frame) 16 4));
  let reader = Netsock.create_reader () in
  Netsock.feed reader (Bytes.of_string "\x00\x00");
  check "reader partial header" (Netsock.poll reader = Ok None);
  Netsock.feed reader (Bytes.of_string "\x00\x03ab");
  check "reader partial payload" (Netsock.poll reader = Ok None);
  Netsock.feed reader (Bytes.of_string "c\x00\x00\x00\x01Z");
  (match Netsock.poll reader with
  | Ok (Some first) -> check_text "reader first" "abc" (bytes_text first)
  | Ok None -> fail "reader first" "expected a frame"
  | Error message -> fail "reader first" message);
  (match Netsock.poll reader with
  | Ok (Some second) -> check_text "reader second" "Z" (bytes_text second)
  | Ok None -> fail "reader second" "expected a frame"
  | Error message -> fail "reader second" message);
  check "reader drained" (Netsock.poll reader = Ok None);
  let oversized = Netsock.create_reader () in
  Netsock.feed oversized (Bytes.of_string "\x00\x01\x00\x01");
  match Netsock.poll oversized with
  | Error message ->
      check_text "reader oversized" "frame length 65537 exceeds 65536" message
  | Ok _ -> fail "reader oversized" "accepted"

(* ------------------------------------------------------------------ *)
(* Netsock loopback: real sockets, real framing. *)

let loopback_address port = Unix.ADDR_INET (Unix.inet_addr_loopback, port)

let ephemeral_port () =
  let socket = Unix.socket Unix.PF_INET Unix.SOCK_STREAM 0 in
  Fun.protect
    ~finally:(fun () -> Unix.close socket)
    (fun () ->
      Unix.bind socket (loopback_address 0);
      match Unix.getsockname socket with
      | Unix.ADDR_INET (_, port) -> port
      | Unix.ADDR_UNIX _ -> failwith "unexpected unix socket")

let in_child thunk =
  match Unix.fork () with
  | 0 ->
      let code =
        try
          let null = Unix.openfile "/dev/null" [ Unix.O_WRONLY ] 0 in
          Unix.dup2 null Unix.stdout;
          Unix.dup2 null Unix.stderr;
          Unix.close null;
          thunk ()
        with
        | Error.Tool_error (code, _) -> Error.to_int code
        | _ -> 70
      in
      Unix._exit code
  | pid -> pid

let connect_retry address attempts =
  let rec attempt remaining =
    let socket = Unix.socket Unix.PF_INET Unix.SOCK_STREAM 0 in
    match Unix.connect socket address with
    | () -> socket
    | exception Unix.Unix_error _ ->
        Unix.close socket;
        if remaining = 0 then failwith "collect never listened";
        ignore (Unix.select [] [] [] 0.01);
        attempt (remaining - 1)
  in
  attempt attempts

let check_netsock_collect () =
  let port = ephemeral_port () in
  let out = temp_path "collect" in
  let pid =
    in_child (fun () ->
        Netsock.command
          [
            "collect";
            "--listen";
            "127.0.0.1:" ^ string_of_int port;
            "--frames";
            "3";
            "--out";
            out;
            "--timeout";
            "5";
          ])
  in
  let client = connect_retry (loopback_address port) 300 in
  let payloads =
    [ Bytes.of_string "AAAAA"; Bytes.of_string "BBBBBB"; Bytes.of_string "CCC" ]
  in
  let expected = Buffer.create 64 in
  List.iter
    (fun payload ->
      match Netsock.pack_frame payload with
      | Ok packed ->
          Buffer.add_bytes expected packed;
          (* Fragment the write: the reader must reassemble across recv calls. *)
          Unix.write client packed 0 2 |> ignore;
          Unix.write client packed 2 (Bytes.length packed - 2) |> ignore
      | Error message -> fail "collect pack" message)
    payloads;
  Unix.close client;
  let status = status_code (waitpid pid) in
  if status <> 0 then
    fail "collect exit" (Printf.sprintf "expected 0, got %d" status);
  check_text "collect file" (Buffer.contents expected) (read_file out)

let check_netsock_collect_partial () =
  let port = ephemeral_port () in
  let out = temp_path "collect-partial" in
  let pid =
    in_child (fun () ->
        Netsock.command
          [
            "collect";
            "--listen";
            "127.0.0.1:" ^ string_of_int port;
            "--frames";
            "2";
            "--out";
            out;
            "--timeout";
            "5";
          ])
  in
  let client = connect_retry (loopback_address port) 300 in
  let packed =
    match Netsock.pack_frame (Bytes.of_string "only") with
    | Ok packed -> packed
    | Error message -> failwith message
  in
  write_all client packed;
  Unix.close client;
  let status = status_code (waitpid pid) in
  if status <> 1 then
    fail "collect partial exit" (Printf.sprintf "expected 1, got %d" status);
  check_text "collect partial file" (Bytes.to_string packed) (read_file out)

let check_netsock_inject () =
  let listener = Unix.socket Unix.PF_INET Unix.SOCK_STREAM 0 in
  Unix.setsockopt listener Unix.SO_REUSEADDR true;
  Unix.bind listener (loopback_address 0);
  Unix.listen listener 1;
  let port =
    match Unix.getsockname listener with
    | Unix.ADDR_INET (_, port) -> port
    | Unix.ADDR_UNIX _ -> failwith "unexpected unix socket"
  in
  let pid =
    in_child (fun () ->
        Netsock.command
          [
            "inject";
            "--connect";
            "127.0.0.1:" ^ string_of_int port;
            "--frames";
            "2";
            "--size";
            "20";
          ])
  in
  let client, _ = Unix.accept listener in
  Unix.close listener;
  let received = read_all client in
  Unix.close client;
  let status = status_code (waitpid pid) in
  if status <> 0 then
    fail "inject exit" (Printf.sprintf "expected 0, got %d" status);
  let frame =
    Netsock.ethernet_frame
      ~destination:(Bytes.of_string "\x02\x00\x00\x00\x00\x02")
      ~source:(Bytes.of_string "\x02\x00\x00\x00\x00\x01")
      ~ether_type:0x0800 ~payload:Bytes.empty ~size:20
  in
  let packed =
    match Netsock.pack_frame frame with
    | Ok packed -> Bytes.to_string packed
    | Error message -> failwith message
  in
  check_text "inject bytes" (packed ^ packed) received

let check_netsock_timeout () =
  let port = ephemeral_port () in
  let out = temp_path "collect-timeout" in
  let started = Unix.gettimeofday () in
  match
    tool_error (fun () ->
        Netsock.command
          [
            "collect";
            "--listen";
            "127.0.0.1:" ^ string_of_int port;
            "--out";
            out;
            "--timeout";
            "0.1";
          ])
  with
  | Some (code, message) ->
      if code <> Error.Usage then
        fail "collect timeout code" ("unexpected exit code: " ^ message)
      else begin
        check_contains "collect timeout message" message "accept timed out: ";
        let elapsed = Unix.gettimeofday () -. started in
        check "collect timeout elapsed" (elapsed < 5.0)
      end
  | None -> fail "collect timeout" "expected a usage error"

(* ------------------------------------------------------------------ *)
(* Qemu.execute against a synthetic process. *)

let serial_ordered = fixture "synthetic/serial_ordered.txt"
let serial_out_of_order = fixture "synthetic/serial_out_of_order.txt"
let serial_missing = fixture "synthetic/serial_missing.txt"
let serial_forbidden = fixture "synthetic/serial_forbidden.txt"

let check_qemu_execute () =
  let fake = write_script "fake-qemu" in
  let slow = write_script "sleep-qemu" in
  let iso = temp_path "iso" in
  let channel = open_out_bin iso in
  close_out channel;
  let serial = Filename.concat (Filename.dirname iso) "serial.log" in
  let base expects forbids exit_code timeout_s =
    {
      Qemu.default with
      Qemu.iso;
      Qemu.serial;
      Qemu.expects;
      Qemu.forbids;
      Qemu.exit_code;
      Qemu.timeout_s;
    }
  in
  let run status boot =
    Unix.putenv "SYNTH_STATUS" (string_of_int status);
    Qemu.execute boot
  in
  let ordered = [ "dread: boot ok"; "dread: test smoke ok" ] in
  Unix.putenv "DREAD_QEMU" fake;
  Unix.putenv "SYNTH_SERIAL" serial_ordered;
  check "qemu pass"
    (tool_error (fun () -> run 1 (base ordered [] (Some 0) 5.0)) = None);
  check_tool_error "qemu odd decode" Error.Fail
    (fun message ->
      check_contains "qemu odd decode" message
        "isa-debug-exit code 1, expected 0 (qemu status 3)")
    (tool_error (fun () -> run 3 (base ordered [] (Some 0) 5.0)));
  check_tool_error "qemu even status" Error.Fail
    (fun message ->
      check_contains "qemu even status" message
        "isa-debug-exit code none, expected 0 (qemu status 2)")
    (tool_error (fun () -> run 2 (base ordered [] (Some 0) 5.0)));
  check "qemu any-exit bypasses"
    (tool_error (fun () -> run 2 (base ordered [] None 5.0)) = None);
  Unix.putenv "SYNTH_SERIAL" serial_out_of_order;
  check_tool_error "qemu out of order" Error.Fail
    (fun message ->
      check_contains "qemu out of order" message
        "marker 'dread: test smoke ok' present but out of order")
    (tool_error (fun () -> run 1 (base ordered [] (Some 0) 5.0)));
  Unix.putenv "SYNTH_SERIAL" serial_missing;
  check_tool_error "qemu missing marker" Error.Fail
    (fun message ->
      check_contains "qemu missing marker" message
        "missing marker 'dread: test smoke ok'")
    (tool_error (fun () -> run 1 (base ordered [] (Some 0) 5.0)));
  Unix.putenv "SYNTH_SERIAL" serial_forbidden;
  check_tool_error "qemu forbidden" Error.Fail
    (fun message ->
      check_contains "qemu forbidden" message "forbidden marker 'panic' present")
    (tool_error (fun () -> run 1 (base ordered [ "panic" ] (Some 0) 5.0)));
  Unix.putenv "DREAD_QEMU" slow;
  check_tool_error "qemu timeout" Error.Fail
    (fun message ->
      check_contains "qemu timeout" message "boot timed out after 0.1s:";
      check_contains "qemu timeout tail" message "serial tail:")
    (tool_error (fun () -> run 1 (base ordered [] (Some 0) 0.1)));
  Unix.putenv "DREAD_QEMU" "/nonexistent/dread-qemu";
  check_tool_error "qemu not in path" Error.Missing
    (fun message ->
      check_contains "qemu not in path" message
        "is not in PATH (run inside the devshell)")
    (tool_error (fun () -> run 1 (base ordered [] (Some 0) 5.0)));
  let not_executable = temp_path "not-executable" in
  let channel = open_out_bin not_executable in
  close_out channel;
  Unix.chmod not_executable 0o644;
  Unix.putenv "DREAD_QEMU" not_executable;
  check_tool_error "qemu cannot run" Error.Usage
    (fun message ->
      check_text "qemu cannot run" ("cannot run " ^ not_executable) message)
    (tool_error (fun () -> run 1 (base ordered [] (Some 0) 5.0)))

let () =
  let binary = Sys.argv.(1) in
  List.iter (check_cli binary) cli_cases;
  check_marker_library ();
  check_exit_decode ();
  check_tail ();
  check_bench_summary ();
  check_bench_budgets ();
  check_netsock_pure ();
  check_netsock_collect ();
  check_netsock_collect_partial ();
  check_netsock_inject ();
  check_netsock_timeout ();
  check_qemu_execute ();
  if !failures <> 0 then begin
    Printf.eprintf "%d parity check(s) failed\n" !failures;
    exit 1
  end;
  Printf.printf "parity: %d CLI fixture(s) and all library cases passed\n"
    (List.length cli_cases)
