(* The harness self-test plus the frozen-fixture parity and the repro
   regressions. It is the last oracle the port has, so it exercises the same
   surfaces as the C++ suite: exit-status
   decode, marker cursor and ordering, budget parsing, qemu argv/config, gate
   state render/parse, workflow lint, netsock frames and bench summaries.

   Output shape matches the C++ suite: failures on stderr, SKIP with a reason
   for a fixture whose output legitimately depends on the environment, and one
   final PASS/FAIL summary line. Any failure makes the command exit non-zero. *)

let checks = ref 0
let failures = ref 0
let skipped = ref 0

let fail name detail =
  incr failures;
  if detail = "" then Printf.eprintf "FAIL  %s\n%!" name
  else Printf.eprintf "FAIL  %s: %s\n%!" name detail

let check name condition =
  incr checks;
  if not condition then fail name ""

let equal_string name expected actual =
  incr checks;
  if expected <> actual then
    fail name (Printf.sprintf "expected %S, got %S" expected actual)

let equal_int name expected actual =
  incr checks;
  if expected <> actual then
    fail name (Printf.sprintf "expected %d, got %d" expected actual)

let equal_int64 name expected actual =
  incr checks;
  if not (Int64.equal expected actual) then
    fail name (Printf.sprintf "expected %Ld, got %Ld" expected actual)

let equal_state name expected actual =
  incr checks;
  if expected <> actual then
    fail name
      (Printf.sprintf "expected %s, got %s" (Gates.to_string expected)
         (Gates.to_string actual))

(* Two checks, as the C++ equal_optional: presence and value. *)
let optional_int name expected actual =
  incr checks;
  (match actual with
  | None -> fail name "expected Some, got None"
  | Some _ -> ());
  incr checks;
  match actual with
  | Some value when value = expected -> ()
  | Some value ->
      fail name (Printf.sprintf "expected %d, got %d" expected value)
  | None -> ()

let same_optional_state name expected actual =
  incr checks;
  (match actual with
  | None -> fail name "expected Some, got None"
  | Some _ -> ());
  incr checks;
  match actual with
  | Some value when value = expected -> ()
  | Some value ->
      fail name
        (Printf.sprintf "expected %s, got %s" (Gates.to_string expected)
           (Gates.to_string value))
  | None -> ()

let expect_error name thunk =
  incr checks;
  match thunk () with
  | exception Error.Tool_error _ -> ()
  | exception exn -> fail name ("unexpected " ^ Printexc.to_string exn)
  | _ -> fail name "expected a Tool_error"

let write_file path text =
  let channel = open_out_bin path in
  Fun.protect
    ~finally:(fun () -> close_out_noerr channel)
    (fun () -> output_string channel text)

let rec mkdir_p path =
  if path = "" || path = "/" || Sys.file_exists path then ()
  else begin
    mkdir_p (Filename.dirname path);
    match Unix.mkdir path 0o755 with
    | () -> ()
    | exception Unix.Unix_error (Unix.EEXIST, _, _) -> ()
  end

let unique_suffix () =
  Printf.sprintf "%d-%.6f" (Unix.getpid ()) (Unix.gettimeofday ())

let temp_dir label =
  let path =
    Filename.concat
      (Filename.get_temp_dir_name ())
      ("dread-selftest-" ^ label ^ "-" ^ unique_suffix ())
  in
  mkdir_p path;
  path

let rec remove_tree path =
  match Unix.lstat path with
  | stat when stat.Unix.st_kind = Unix.S_DIR -> (
      (try Unix.chmod path 0o700 with Unix.Unix_error _ -> ());
      match Sys.readdir path with
      | entries -> (
          Array.iter
            (fun name -> remove_tree (Filename.concat path name))
            entries;
          try Unix.rmdir path with Unix.Unix_error _ -> ())
      | exception Sys_error _ -> (
          try Unix.rmdir path with Unix.Unix_error _ -> ()))
  | _ -> ( try Unix.unlink path with Unix.Unix_error _ -> ())
  | exception Unix.Unix_error _ -> ()

(* ------------------------------------------------------------------ *)
(* Exit-status decode, markers and frames. *)

let exit_codes () =
  optional_int "status 1 decodes to 0" 0 (Qemu.decode_exit_status 1);
  optional_int "status 3 decodes to 1" 1 (Qemu.decode_exit_status 3);
  optional_int "status 5 decodes to 2" 2 (Qemu.decode_exit_status 5);
  check "status 0 is not a debug exit" (Qemu.decode_exit_status 0 = None);
  check "an even status is not a debug exit" (Qemu.decode_exit_status 2 = None);
  check "a signal is not a debug exit" (Qemu.decode_exit_status (-1) = None)

let markers () =
  let ordered =
    {
      Qemu.m_expects = [ "dread: boot ok"; "dread: test smoke ok" ];
      m_forbids = [];
    }
  in
  check "ordered markers pass"
    (Qemu.check_markers "dread: boot ok\ndread: test smoke ok" ordered = []);
  let out_of_order =
    Qemu.check_markers "dread: test smoke ok\ndread: boot ok" ordered
  in
  equal_int "out-of-order markers fail once" 1 (List.length out_of_order);
  check "out-of-order markers are named"
    (match out_of_order with
    | first :: _ -> Text.contains first "out of order"
    | [] -> false);
  let missing = Qemu.check_markers "dread: boot ok" ordered in
  equal_int "a missing marker fails once" 1 (List.length missing);
  check "a missing marker is named"
    (match missing with
    | first :: _ -> Text.contains first "missing"
    | [] -> false);
  let forbidden = { Qemu.m_expects = []; m_forbids = [ "dread: panic" ] } in
  equal_int "a forbidden marker fails" 1
    (List.length (Qemu.check_markers "dread: panic" forbidden))

let frames () =
  let payload = Bytes.of_string "\x01\x02\x03\x04" in
  let packed =
    match Netsock.pack_frame payload with
    | Ok packed -> packed
    | Error message ->
        fail "pack frame" message;
        Bytes.empty
  in
  equal_int "packed length"
    (Netsock.header + Bytes.length payload)
    (Bytes.length packed);
  let reader = Netsock.create_reader () in
  Netsock.feed reader (Bytes.sub packed 0 2);
  check "half a header yields no frame" (Netsock.poll reader = Ok None);
  Netsock.feed reader (Bytes.sub packed 2 (Bytes.length packed - 2));
  (match Netsock.poll reader with
  | Ok (Some first) -> check "a frame round-trips" (first = payload)
  | Ok None -> fail "a frame round-trips" "no frame"
  | Error message -> fail "a frame round-trips" message);
  (match Netsock.pack_frame (Bytes.of_string "\x09") with
  | Ok frame -> Netsock.feed reader frame
  | Error message -> fail "first of two frames" message);
  (match Netsock.pack_frame (Bytes.of_string "\x08") with
  | Ok frame -> Netsock.feed reader frame
  | Error message -> fail "second of two frames" message);
  (match Netsock.poll reader with
  | Ok (Some nine) -> check "first of two frames" (nine = Bytes.of_string "\x09")
  | Ok None -> fail "first of two frames" "no frame"
  | Error message -> fail "first of two frames" message);
  (match Netsock.poll reader with
  | Ok (Some eight) ->
      check "second of two frames" (eight = Bytes.of_string "\x08")
  | Ok None -> fail "second of two frames" "no frame"
  | Error message -> fail "second of two frames" message);
  check "the buffer is drained" (Netsock.poll reader = Ok None);
  let length = Netsock.max_frame + 1 in
  let oversize = Bytes.make Netsock.header '\000' in
  Bytes.set oversize 0 (Char.chr ((length lsr 24) land 0xff));
  Bytes.set oversize 1 (Char.chr ((length lsr 16) land 0xff));
  Bytes.set oversize 2 (Char.chr ((length lsr 8) land 0xff));
  Bytes.set oversize 3 (Char.chr (length land 0xff));
  let hostile = Netsock.create_reader () in
  Netsock.feed hostile oversize;
  check "an oversize frame is rejected"
    (match Netsock.poll hostile with Error _ -> true | Ok _ -> false);
  let frame =
    Netsock.ethernet_frame
      ~destination:(Bytes.of_string "\x02\x00\x00\x00\x00\x02")
      ~source:(Bytes.of_string "\x02\x00\x00\x00\x00\x01")
      ~ether_type:0x0800 ~payload:Bytes.empty ~size:64
  in
  equal_int "a frame is padded to the requested size" 64 (Bytes.length frame);
  equal_int "ethertype high byte" 0x08 (Char.code (Bytes.get frame 12));
  equal_int "ethertype low byte" 0x00 (Char.code (Bytes.get frame 13))

(* ------------------------------------------------------------------ *)
(* Budgets, bench summaries and the bench gates. *)

let budgets () =
  let lines =
    [ "# a comment"; "shape_packets = 10000"; ""; "doorbells_max_per_burst=32" ]
  in
  let values = Budgets.parse lines "budget.txt" in
  equal_int64 "a parsed value" 10000L
    (Option.value (List.assoc_opt "shape_packets" values) ~default:(-1L));
  equal_int64 "spaces around '=' are optional" 32L
    (Option.value
       (List.assoc_opt "doorbells_max_per_burst" values)
       ~default:(-1L));
  expect_error "no '='" (fun () ->
      ignore (Budgets.parse [ "no equals here" ] "x"));
  expect_error "bad key" (fun () -> ignore (Budgets.parse [ "Shape = 1" ] "x"));
  expect_error "duplicate key" (fun () ->
      ignore (Budgets.parse [ "a = 1"; "a = 2" ] "x"));
  expect_error "non-integer value" (fun () ->
      ignore (Budgets.parse [ "a = fast" ] "x"));
  expect_error "negative value" (fun () ->
      ignore (Budgets.parse [ "a = -1" ] "x"))

let summaries () =
  let text =
    "noise\n\
     dread: shape packets=10000 allocs_per_packet=0 copies_per_packet=0 \
     doorbells=313 cycles_per_packet=120\n"
  in
  (match Bench.parse_summary text Bench.Shape with
  | Ok shape ->
      equal_string "packets parsed" "10000"
        (Option.value (List.assoc_opt "packets" shape) ~default:"");
      check "numbers parse" (Bench.number shape "cycles_per_packet" = Ok 120L)
  | Error message -> fail "packets parsed" message);
  equal_string "the last summary line wins" "2"
    (match
       Bench.parse_summary "dread: uapi packets=1\ndread: uapi packets=2\n"
         Bench.Uapi
     with
    | Ok summary -> Option.value (List.assoc_opt "packets" summary) ~default:""
    | Error message ->
        fail "the last summary line wins" message;
        "");
  check "missing summary"
    (match Bench.parse_summary "nothing here" Bench.Shape with
    | Error _ -> true
    | Ok _ -> false);
  check "non-integer counter"
    (match Bench.number [ ("packets", "many") ] "packets" with
    | Error _ -> true
    | Ok _ -> false)

let shape_summary packets allocations copies doorbells cycles =
  [
    ("packets", Int64.to_string packets);
    ("allocs_per_packet", Int64.to_string allocations);
    ("copies_per_packet", Int64.to_string copies);
    ("doorbells", Int64.to_string doorbells);
    ("cycles_per_packet", Int64.to_string cycles);
  ]

let set_string key value summary = (key, value) :: List.remove_assoc key summary
let set_budget key value summary = (key, value) :: List.remove_assoc key summary

let shape_gate () =
  let budgets =
    [
      ("cycles_per_packet_64b", 201L);
      ("shape_packets", 10000L);
      ("allocations_per_packet", 0L);
      ("copies_per_packet", 0L);
      ("doorbells_max_per_burst", 32L);
      ("shape_cycles_per_packet", 0L);
      ("uapi_syscalls_per_packet", 0L);
    ]
  in
  let problems summary budget uapi =
    match Bench.datapath_problems summary budget uapi with
    | Ok problems -> problems
    | Error message -> [ message ]
  in
  let good = shape_summary 10000L 0L 0L 313L 120L in
  check "a good shape run passes" (problems good budgets false = []);
  check "a copy fails the gate"
    (problems (set_string "copies_per_packet" "1" good) budgets false <> []);
  check "an allocation fails the gate"
    (problems (set_string "allocs_per_packet" "1" good) budgets false <> []);
  check "ceil(10000/32)=313 doorbells are allowed, 314 are not"
    (problems (set_string "doorbells" "314" good) budgets false <> []);
  check "one syscall per packet fails the uapi gate"
    (problems (set_string "syscalls_per_packet" "1" good) budgets true <> []);
  check "zero syscalls per packet passes the uapi gate"
    (problems (set_string "syscalls_per_packet" "0" good) budgets true = []);
  let recorded = set_budget "shape_cycles_per_packet" 100L budgets in
  check "a recorded cycle budget is compared"
    (problems (set_string "cycles_per_packet" "150" good) recorded false <> []);
  check "a zero cycle budget records instead of comparing"
    (problems (set_string "cycles_per_packet" "150" good) budgets false = [])

let latency_gate () =
  let budgets =
    [
      ("rt_wakeup_p999_us", 50L);
      ("rt_wakeup_max_us", 200L);
      ("threaded_irq_p999_us", 0L);
      ("irq_off_max_us", 0L);
      ("preempt_off_max_us", 0L);
      ("context_switch_max_us", 0L);
    ]
  in
  let good = [ ("wakeup_p999_us", "40"); ("wakeup_max_us", "150") ] in
  check "a good latency run passes" (Bench.latency_problems good budgets = Ok []);
  check "a p999 over budget fails"
    (Bench.latency_problems (set_string "wakeup_p999_us" "60" good) budgets
    <> Ok []);
  check "latency needs the two wakeup counters"
    (match Bench.latency_problems [ ("wakeup_p999_us", "40") ] budgets with
    | Error _ -> true
    | Ok _ -> false)

let throughput () =
  check "a numeric pps passes"
    (Bench.throughput_problems [ ("packets", "1000"); ("pps", "123.5") ] = Ok []);
  check "zero packets fails"
    (Bench.throughput_problems [ ("packets", "0"); ("pps", "1") ] <> Ok []);
  check "a missing pps fails"
    (Bench.throughput_problems [ ("packets", "10") ] <> Ok []);
  check "a non-numeric pps fails"
    (Bench.throughput_problems [ ("packets", "10"); ("pps", "fast") ] <> Ok [])

let flag_parsing () =
  let spec = { Parsed.booleans = [ "check"; "write" ]; valued = [ "iso" ] } in
  let parsed =
    Parsed.parse
      [ "--check"; "--iso=x.iso"; "positional"; "--"; "bash"; "-c" ]
      spec
  in
  check "a boolean flag is set" (Parsed.has parsed "check");
  equal_string "an inline value is parsed" "x.iso"
    (Parsed.value parsed "iso" "");
  equal_int "positionals before -- are collected" 1
    (List.length (Parsed.positionals parsed));
  equal_int "the remainder is untouched" 2
    (List.length (Parsed.remainder parsed));
  expect_error "an unknown flag is a usage error" (fun () ->
      ignore (Parsed.parse [ "--nope" ] spec));
  expect_error "a boolean flag takes no value" (fun () ->
      ignore (Parsed.parse [ "--check=1" ] spec));
  expect_error "a valued flag needs a value" (fun () ->
      ignore (Parsed.parse [ "--iso" ] spec));
  let sizes =
    Parsed.parse [ "--iso"; "12" ] { Parsed.booleans = []; valued = [ "iso" ] }
  in
  equal_int "an integer value is parsed" 12 (Parsed.int_value sizes "iso" 0);
  expect_error "a non-integer value is a usage error" (fun () ->
      ignore
        (Parsed.int_value
           (Parsed.parse [ "--iso"; "fast" ]
              { Parsed.booleans = []; valued = [ "iso" ] })
           "iso" 0))

(* ------------------------------------------------------------------ *)
(* Gate states and rendering. *)

let synthetic_tier label ready why =
  { Gates.label; claim = ""; probe = (fun () -> { Gates.ready; why }) }

let gate_states () =
  same_optional_state "PASS parses" Gates.Pass (Gates.parse_state "PASS");
  same_optional_state "FAIL parses" Gates.Fail (Gates.parse_state "FAIL");
  same_optional_state "SKIP parses" Gates.Skip (Gates.parse_state "SKIP");
  same_optional_state "PENDING parses" Gates.Pending
    (Gates.parse_state "PENDING");
  check "a lowercase state is not a state" (Gates.parse_state "pass" = None);
  equal_state "an absent subject is SKIP even if a stale file says PASS"
    Gates.Skip
    (Gates.effective (synthetic_tier "selftest-absent" false "not present"))
      .Gates.state;
  equal_state "a present subject that never ran is PENDING" Gates.Pending
    (Gates.effective (synthetic_tier "selftest-never-ran" true "")).Gates.state;
  let pending =
    [ { Gates.name = "host"; state = Gates.Pending; detail = "not run" } ]
  in
  check "PENDING is not a failure by default"
    (not (Gates.status_failed pending false));
  check "PENDING is a failure under --strict" (Gates.status_failed pending true);
  let failed =
    [ { Gates.name = "host"; state = Gates.Fail; detail = "exit 1" } ]
  in
  check "FAIL is always a failure" (Gates.status_failed failed false);
  let record =
    {
      Gates.outcome = Gates.Fail;
      seconds = 1.5;
      utc = "2026-01-01T00:00:00Z";
      note = "two\nlines";
      command = [ "bash"; "-c"; "echo hi" ];
    }
  in
  let rendered = Gates.render_state record in
  let parsed = Gates.parse_state_text rendered in
  equal_string "the rendered status round-trips" "FAIL"
    (Option.value (List.assoc_opt "status" parsed) ~default:"");
  equal_string "seconds are fixed to three places" "1.500"
    (Option.value (List.assoc_opt "seconds" parsed) ~default:"");
  equal_string "a newline is escaped" "two\\nlines"
    (Option.value (List.assoc_opt "detail" parsed) ~default:"");
  equal_string "the command is one line" "bash -c echo hi"
    (Option.value (List.assoc_opt "command" parsed) ~default:"");
  same_optional_state "the recorded state is read back" Gates.Fail
    (match List.assoc_opt "status" parsed with
    | Some status -> Gates.parse_state status
    | None -> None);
  check "an unreadable state is not a state" (Gates.parse_state "GREEN" = None)

(* ------------------------------------------------------------------ *)
(* Root resolution and the tree predicates. *)

let is_regular path =
  match Unix.stat path with
  | stat -> stat.Unix.st_kind = Unix.S_REG
  | exception Unix.Unix_error _ -> false

let has_marker_ancestor path =
  let rec walk candidate =
    let marked =
      is_regular (Filename.concat candidate "dread")
      && is_regular (Filename.concat candidate "CMakeLists.txt")
    in
    if marked then true
    else
      let parent = Filename.dirname candidate in
      if parent = candidate then false else walk parent
  in
  walk path

let root_resolution () =
  let base = temp_dir "root" in
  mkdir_p (Filename.concat base "nested/deeper");
  write_file (Filename.concat base "dread") "\n";
  write_file (Filename.concat base "CMakeLists.txt") "\n";
  (match
     Tree.find_root ~start:(Filename.concat base "nested/deeper") ~env_root:""
   with
  | Some found ->
      check "a nested directory finds its root" true;
      equal_string "the root is the marker directory" base found
  | None ->
      fail "a nested directory finds its root" "no root";
      fail "the root is the marker directory" "no root");
  (match Tree.find_root ~start:base ~env_root:"/nowhere" with
  | Some overridden ->
      check "DREAD_ROOT resolves" true;
      equal_string "DREAD_ROOT overrides the walk" "/nowhere" overridden
  | None ->
      fail "DREAD_ROOT resolves" "no root";
      fail "DREAD_ROOT overrides the walk" "no root");
  check "the temporary tree is a root for its own descendants"
    (has_marker_ancestor base);
  let bare = temp_dir "bare" in
  mkdir_p (Filename.concat bare "child");
  check "the bare tree has no marker ancestor" (not (has_marker_ancestor bare));
  check "no marker ancestor means no root"
    (Tree.find_root ~start:(Filename.concat bare "child") ~env_root:"" = None);
  remove_tree bare;
  check "a .cpp file matches" (Tree.matches_suffix "src/a.cpp" [ ".cpp" ]);
  check "assembly does not match"
    (not (Tree.matches_suffix "src/a.S" [ ".cpp"; ".cc" ]));
  check "a path prefix matches"
    (Tree.starts_with "dreados/kernel/mm/x.cpp" "dreados");
  check "a prefix stops at a component"
    (not (Tree.starts_with "dreadosx/a.cpp" "dreados"));
  let files = Tree.files () in
  check "a source file is indexed" (List.mem "dreadtools/lib/gates.ml" files);
  check "build output is not indexed"
    (not (List.mem "build/debug/main.o" files));
  check "VCS metadata is not indexed"
    (not
       (List.exists (fun path -> String.starts_with ~prefix:".git/" path) files));
  let explicit =
    [
      "dreados/kernel/mm/buddy.cpp";
      "dreados/kernel/linker.ld";
      "dreadstd/justfile";
    ]
  in
  check "a directory holds a suffix"
    (Tree.any_under explicit "dreados/kernel/mm" [ ".cpp" ]);
  check "an absent directory holds nothing"
    (not (Tree.any_under explicit "dreados/kernel/net" [ ".cpp" ]));
  check "a suffix that is absent matches"
    (not (Tree.any_under explicit "dreados/kernel" [ ".S" ]));
  remove_tree base

(* ------------------------------------------------------------------ *)
(* Workflows, compile database, tidy probe, format targets, process. *)

let workflow_lint () =
  let commands = [ "check"; "test" ] in
  let job =
    "jobs:\n\
    \  gate:\n\
    \    runs-on: self-hosted\n\
    \    timeout-minutes: 45\n\
    \    steps:\n\
    \      - run: ./dread check\n"
  in
  check "a complete workflow passes"
    (Workflows.problems "ci.yml" job commands = []);
  check "a job without runs-on or a timeout fails"
    (Workflows.problems "ci.yml"
       "jobs:\n  gate:\n    steps:\n      - run: ./dread check\n" commands
    <> []);
  let unknown =
    Workflows.problems "ci.yml"
      (job ^ "      - run: ./dread dropped\n")
      commands
  in
  equal_int "an unknown subcommand fails" 1 (List.length unknown);
  check "the unknown subcommand is named"
    (match unknown with
    | first :: _ -> Text.contains first "dropped"
    | [] -> false);
  check "a subcommand with no token is not a call"
    (Workflows.problems "ci.yml" (job ^ "      - run: ./dread\n") commands = []);
  check "a mention in a comment is not a call"
    (Workflows.problems "ci.yml"
       (job ^ "# run ./dread check locally\n")
       commands
    = [])

let compile_database () =
  let database =
    "[{\"directory\": \"/x\", \"file\": \"/a/b.cpp\"}, {\"file\": \
     \"/a/c.cpp\"}, {\"file\": \"/a/b.cpp\"}]"
  in
  let units = Tidy.units database in
  equal_int "a unit is listed once" 2 (List.length units);
  equal_string "the first unit wins the order" "/a/b.cpp"
    (match units with first :: _ -> first | [] -> "");
  check "an empty database has no units" (Tidy.units "[]" = []);
  check "an entry without a file has no unit" (Tidy.units "[{}]" = []);
  check "a malformed compile database is rejected"
    (match Tidy.units "{not json" with
    | exception Error.Tool_error _ -> true
    | _ -> false);
  let merged =
    Tidy.merge
      [
        ("/db/debug", [ "/a/b.cpp"; "/a/c.cpp" ]);
        ("/db/host", [ "/a/b.cpp"; "/a/d.cpp" ]);
      ]
  in
  equal_int "a file in two databases is linted once" 3 (List.length merged);
  check "the first database wins a duplicate"
    (List.mem ("/db/debug", "/a/b.cpp") merged);
  check "a unique unit keeps its own database"
    (List.mem ("/db/host", "/a/d.cpp") merged)

let tidy_probe () =
  let database =
    "[{\"directory\": \"/x\", \"command\": \"/nix/store/bin/clang++ -c \
     /a/b.cpp\", \"file\": \"/a/b.cpp\"}]"
  in
  equal_string "the compiler is the first word of the first command"
    "/nix/store/bin/clang++" (Tidy.compiler database);
  equal_string "a database with no command falls back to clang++" "clang++"
    (Tidy.compiler "[]");
  equal_string "a command that is not a string falls back to clang++" "clang++"
    (Tidy.compiler "[{\"command\": 3}]");
  let probe =
    "ignoring nonexistent directory \"/nope\"\n\
     #include \"...\" search starts here:\n\
     /a/relative/dir\n\
     #include <...> search starts here:\n\
    \ /usr/lib/clang/23/include\n\
    \ /usr/include/c++/16\n\
    \ /Library/Frameworks/One.framework (framework directory)\n\
    \ /usr/include/c++/16\n\
     End of search list.\n"
  in
  let includes = Tidy.system_includes probe in
  equal_int "only absolute, non-framework directories are taken once" 2
    (List.length includes);
  equal_string "the c++ directory survives the filter" "/usr/include/c++/16"
    (match includes with _ :: second :: _ -> second | _ -> "");
  check "a probe with no search list yields no includes"
    (Tidy.system_includes "no search list" = [])

let tidy_rewrite () =
  let pch_database =
    "[{\"directory\": \"/b\", \"command\": \"clang++ -include \
     /repo/prelude.hpp -Winvalid-pch -Xclang -include-pch -Xclang \
     /b/cmake_pch.hxx.pch -Xclang -include -Xclang /b/cmake_pch.hxx -c \
     /src/a.cpp\", \"file\": \"/src/a.cpp\"}]"
  in
  let stripped = Tidy.rewrite_database pch_database in
  check "pch include flags are stripped"
    (not (Text.contains stripped "include-pch"));
  check "the cmake pch wrapper is stripped"
    (not (Text.contains stripped "cmake_pch.hxx"));
  check "the explicit prelude include stays"
    (Text.contains stripped "/repo/prelude.hpp");
  check "the source stays" (Text.contains stripped "/src/a.cpp");
  let plain =
    "[{\"directory\": \"/b\", \"command\": \"clang++ -include \
     /repo/prelude.hpp -c /src/a.cpp\", \"file\": \"/src/a.cpp\"}]"
  in
  check "a database without pch flags keeps its command"
    (Text.contains (Tidy.rewrite_database plain) "-include /repo/prelude.hpp");
  let spaced =
    Tidy.rewrite_database
      "[{\"directory\": \"/b\", \"command\": \"clang++ -Xclang -include-pch \
       -Xclang '/b/my pch.pch' -include '/repo/my prelude.hpp' -c '/src/a \
       b.cpp'\", \"file\": \"/src/a b.cpp\"}]"
  in
  check "a spaced source path stays intact"
    (Text.contains spaced "'/src/a b.cpp'");
  check "a spaced prelude path stays intact"
    (Text.contains spaced "'/repo/my prelude.hpp'");
  check "a spaced user pch path is preserved"
    (Text.contains spaced "my pch.pch");
  let arguments =
    Tidy.rewrite_database
      "[{\"directory\": \"/b\", \"arguments\": [\"clang++\", \"-include-pch\", \
       \"/b/cmake_pch.hxx.pch\", \"-include\", \"/repo/prelude.hpp\", \"-c\", \
       \"/src/a.cpp\"], \"file\": \"/src/a.cpp\"}]"
  in
  check "an arguments database strips include-pch"
    (not (Text.contains arguments "-include-pch"));
  check "an arguments database keeps the prelude"
    (Text.contains arguments "/repo/prelude.hpp");
  check "a non-cmake include-pch is preserved"
    (Tidy.strip_pch_flags
       [ "-Xclang"; "-include-pch"; "-Xclang"; "/b/other.pch"; "-c"; "a.cpp" ]
    = [ "-Xclang"; "-include-pch"; "-Xclang"; "/b/other.pch"; "-c"; "a.cpp" ]);
  check "a plain cmake pch include is stripped"
    (Tidy.strip_pch_flags [ "-include"; "/b/cmake_pch.hxx"; "-c"; "a.cpp" ]
    = [ "-c"; "a.cpp" ]);
  check "the prelude include is not mistaken for a pch"
    (Tidy.strip_pch_flags [ "-include"; "/repo/prelude.hpp" ]
    = [ "-include"; "/repo/prelude.hpp" ]);
  check "the generated pch TU is not linted"
    (Tidy.units
       "[{\"file\": \"/b/cmake_pch.hxx.cxx\"}, {\"file\": \"/a/b.cpp\"}]"
    = [ "/a/b.cpp" ])

let process_helpers () =
  equal_int "a zero wait status is a zero exit" 0
    (Proc.decode_wait_status (Unix.WEXITED 0));
  equal_int "an exit code is decoded" 3
    (Proc.decode_wait_status (Unix.WEXITED 3));
  equal_int "a signal is reported as 128+n" 137
    (Proc.decode_wait_status (Unix.WSIGNALED Sys.sigkill));
  equal_int "a child that cannot start is -1" (-1)
    (Proc.decode_wait_status (Unix.WSTOPPED 0))

(* ------------------------------------------------------------------ *)
(* The `using` style checker, against temporary sources. *)

let quietly thunk =
  let path = Filename.temp_file "dread-style-out" "" in
  let descriptor = Unix.openfile path [ Unix.O_TRUNC; Unix.O_WRONLY ] 0o600 in
  flush stdout;
  let saved = Unix.dup Unix.stdout in
  Unix.dup2 descriptor Unix.stdout;
  Unix.close descriptor;
  Fun.protect
    ~finally:(fun () ->
      flush stdout;
      Unix.dup2 saved Unix.stdout;
      Unix.close saved;
      try Sys.remove path with Sys_error _ -> ())
    thunk

let style_checks () =
  let analyse text = Style.analyse ~path:"x.cpp" ~text in
  let clean text = analyse text = [] in
  let reported ?(path = "x.cpp") text needle =
    List.exists
      (fun (violation : Style.violation) ->
        match violation with
        | { Style.reason; _ } -> Text.contains reason needle)
      (Style.analyse ~path ~text)
  in
  let count text = List.length (analyse text) in
  check "a namespace-scope block at the narrowest scope passes"
    (clean
       {|#include <dreadstd/core/nums.hpp>

namespace
{
using dreadstd::core::u32;

void one()
{
    u32 value{0};
}

void two()
{
    u32 other{0};
}
}  // namespace
|});
  check "a qualified use site is flagged"
    (reported {|void one()
{
    dreadstd::u32 value = 0;
}
|} "qualified use");
  check "a using declaration is not a qualified use"
    (not
       (reported {|void one() { using dreadstd::u32; u32 value = 0; }
|}
          "qualified use"));
  check "comments, strings, characters and raw strings are ignored"
    (clean
       {|// dreadstd::u32 in a line comment
/* dreadstd::u32 in a block comment */
namespace dreadstd::platform
{
}  // namespace dreadstd::platform
[[noreturn]] auto dreadstd::platform::halt() noexcept -> void
{
}
void f()
{
    const char* text{"dreadstd::u32"};
    const char letter{'d'};
    auto raw{R"tag(dreadstd::u32)tag"};
}
|});
  check "a namespace opener and its closer are not use sites"
    (clean
       {|namespace dreadstd::platform
{
}  // namespace dreadstd::platform
|});
  check "an out-of-line definition is not a use site"
    (clean
       {|[[noreturn]] auto dreadstd::platform::halt() noexcept -> void
{
}
|});
  check "using namespace is flagged"
    (reported {|using namespace std;
|} "using namespace");
  check "an unsorted block is flagged"
    (reported
       {|using dreadstd::u32;
using dreadstd::Atomic;

void one() { u32 a; Atomic b; }
void two() { u32 c; Atomic d; }
|}
       "not sorted");
  check "ordering compares the imported name, not the namespace path"
    (clean
       {|using dreadstd::detail::CreditCounter;
using dreadstd::Credits;

void one() { CreditCounter a; Credits b; }
void two() { CreditCounter c; Credits d; }
|});
  check "a function-scope declaration is the narrowest scope"
    (clean
       {|namespace
{
void only()
{
    using dreadstd::u32;
    u32 value{0};
}
}
|});
  check "a use confined to a class is declared in the enclosing namespace"
    (clean
       {|namespace
{
using dreadstd::u32;

struct Packet
{
    u32 length;
};
}
|});
  check "a file-scope declaration for a class use is wider than needed"
    (reported
       {|using dreadstd::u32;

namespace one
{
struct Packet
{
    u32 length;
};
}
|}
       "wider than needed");
  check "a declaration wider than its uses is flagged"
    (reported
       {|using dreadstd::u32;

void one()
{
    u32 value = 0;
}
|}
       "wider than needed");
  check "a declaration narrower than its uses is flagged"
    (reported
       {|struct Packet
{
    using dreadstd::u32;
    u32 length;
};
|}
       "narrower than its uses");
  check "a declaration after a statement is flagged"
    (reported
       {|void main()
{
    int x = 0;
    using dreadstd::u32;
    u32 y = 0;
}
|}
       "not at the top");
  check "a use outside every declaration of the name is not attributed"
    (clean
       {|namespace one
{
using dreadstd::u32;
void f() { u32 a; }
void h() { u32 b; }
}
namespace two
{
void g() { u32 c; }
}
|});
  check "a wider declaration names the namespace it should sit in"
    (reported
       {|using dreadstd::u32;

namespace outer
{
void one() { u32 a; }
void two() { u32 b; }
}
|}
       "all uses are in namespace outer");
  check "each use belongs to the innermost declaration of the name"
    (clean
       {|using dreadstd::u32;

void one()
{
    using dreadstd::u32;
    u32 value{0};
}
|});
  check "an outer declaration spanning sibling functions is wider than needed"
    (reported
       {|using dreadstd::u32;

namespace outer
{
namespace inner
{
void one() { u32 a; }
void two() { u32 b; }
}
}
|}
       "wider than needed");
  check "a macro that names a using-declaration is not classified"
    (clean {|#define BEGIN_USING using namespace std
|});
  let prelude_analyse path text =
    Style.analyse_with_prelude ~prelude:[ "u32" ] ~path ~text
  in
  check "a using of a prelude name is flagged in a .cpp"
    (List.exists
       (fun (violation : Style.violation) ->
         Text.contains violation.Style.reason "using of prelude name u32")
       (prelude_analyse "x.cpp"
          {|using dreadstd::core::u32;

void one()
{
    u32 value{0};
}
|}));
  check "a leading-:: using of a prelude name is flagged in a .cpp"
    (List.exists
       (fun (violation : Style.violation) ->
         Text.contains violation.Style.reason "using of prelude name u32")
       (prelude_analyse "x.cpp"
          {|using ::dreadstd::core::u32;

void one()
{
    u32 value{0};
}
|}));
  check "a using of a non-prelude name is fine"
    (prelude_analyse "x.cpp"
       {|void one()
{
    using dreadstd::core::u64;
    u64 value{0};
}
|}
    = []);
  check "the prelude's own using declarations are not flagged"
    (prelude_analyse "dreadstd/include/dreadstd/prelude.hpp"
       {|using dreadstd::core::u32;
using dreadstd::core::u64;
|}
    = []);
  check "a prelude-name using in a header stays out of the .cpp rule"
    (prelude_analyse "x.hpp" {|using dreadstd::core::u32;
|} = []);
  equal_int "the prelude name list is read from the header" 2
    (List.length
       (Style.prelude_names_of_text
          "using dreadstd::core::u32;\nusing dreadstd::core::u64;\n"));
  let root = temp_dir "style-prelude" in
  mkdir_p (Filename.concat root "dreadstd/include/dreadstd");
  write_file
    (Filename.concat root "dreadstd/include/dreadstd/prelude.hpp")
    "using dreadstd::core::u32;\n";
  let names = Style.prelude_names ~root in
  equal_int "the prelude names come from the file at root" 1 (List.length names);
  check "the parsed prelude name is the header's name" (List.mem "u32" names);
  remove_tree root;
  (* Copy-initialized declarations. Given a C++ source, when a variable is
     declared with `=`, then the line is flagged; when the `=` is an
     assignment, an operator, an alias, an enumerator or a default argument,
     it is not. *)
  check "a plain copy-initialized declaration is flagged"
    (reported {|void one()
{
    Packet value = make();
}
|} "copy-initialized");
  check "a const copy-initialized declaration is flagged"
    (reported
       {|void one()
{
    const Packet value = make();
    Packet const other = make();
}
|}
       "copy-initialized");
  check "a constexpr constant with a copy initializer is flagged"
    (reported {|constexpr usize Limit = 4;
|} "copy-initialized");
  check "an auto declaration with a copy initializer is flagged"
    (reported {|void one()
{
    auto count = total();
}
|} "copy-initialized");
  check "a default member initializer with = is flagged"
    (reported {|struct Packet
{
    int length = 0;
};
|} "copy-initialized");
  check "a for-init declaration with = is flagged"
    (reported
       {|void one(usize count)
{
    for (usize i = 0; i < count; ++i) {
    }
}
|}
       "copy-initialized");
  check "an if-init declaration with = is flagged"
    (reported
       {|void one()
{
    if (auto found = lookup()) {
    }
}
|}
       "copy-initialized");
  check "a structured binding with = is flagged"
    (reported
       {|void one()
{
    auto [low, high] = bounds();
}
|}
       "copy-initialized");
  check "a copy-initialized lambda is flagged"
    (reported
       {|void one()
{
    auto const clamp = [](int value) { return value; };
}
|}
       "copy-initialized");
  check "a pointer and a reference declarator with = is flagged"
    (reported
       {|void one(Packet* packet)
{
    Packet* copy = packet;
    Packet& alias = *packet;
    Packet&& moved = make();
}
|}
       "copy-initialized");
  check "a plain assignment is not flagged"
    (not
       (reported
          {|void one()
{
    Packet value;
    value = make();
}
|}
          "copy-initialized"));
  check "a member and an indexed assignment are not flagged"
    (not
       (reported
          {|void one(Packet& packet, Packet& box)
{
    packet.length = 0;
    box[0] = packet;
    *box.data = 0;
}
|}
          "copy-initialized"));
  check "compound assignments and comparisons are not flagged"
    (not
       (reported
          {|void one(int value, int limit)
{
    value += 2;
    value *= 3;
    value <<= 1;
    value &= limit;
    if (value == limit) {
    }
    if (value <= limit) {
    }
    if (value != limit) {
    }
    while (value < limit) {
    }
}
|}
          "copy-initialized"));
  check "= default, = delete and = 0 are not flagged"
    (not
       (reported
          {|struct Packet
{
    Packet() = default;
    Packet(const Packet&) = delete;
    Packet& operator=(const Packet&) = default;
    virtual usize size() const = 0;
};
|}
          "copy-initialized"));
  check "a using alias is not flagged"
    (not (reported {|using U32 = dreadstd::core::u32;
|} "copy-initialized"));
  check "enumerators are not flagged"
    (not
       (reported
          {|enum class Kind : u32
{
    Input = 1,
    Output = 2,
};
|}
          "copy-initialized"));
  check "template and function default arguments are not flagged"
    (not
       (reported
          {|template <usize Capacity = 4>
struct Ring
{
    void reset(usize fill = 0);
};
|}
          "copy-initialized"));
  check "operator definitions are not flagged"
    (not
       (reported
          {|struct Packet
{
    bool operator==(const Packet& other) const;
    Packet& operator=(Packet&& other) = default;
};
|}
          "copy-initialized"));
  check "strings and comments are not flagged"
    (not
       (reported
          {|void one()
{
    // int bogus = 5;
    sink("int bogus = 5");
}
|}
          "copy-initialized"));
  check "a control-paren assignment is not flagged"
    (not
       (reported
          {|void one(Source& source)
{
    if ((value = source.next())) {
    }
}
|}
          "copy-initialized"));
  (* Reviewer-found gaps. Given the shapes below, when style runs, then each
     declaration is flagged and each non-declaration is not. *)
  check "a typed array declaration is flagged"
    (reported
       {|void one()
{
    int arr[3] = {1, 2, 3};
    char buf[16] = {};
}
|}
       "copy-initialized");
  check "an indexed assignment on a numeric subscript is not flagged"
    (not
       (reported
          {|void one(Box& box)
{
    box[0] = packet;
    box.at(2) = packet;
}
|}
          "copy-initialized"));
  check "a bitfield default member initializer is flagged"
    (reported
       {|struct B
{
    u32 x : 3 = 1;
    u32 y : 16 = 2;
};
|}
       "copy-initialized");
  check "a declarator after decltype is flagged"
    (reported
       {|void one()
{
    decltype(signal) y = signal;
}
|}
       "copy-initialized");
  check "a function-pointer declarator is flagged"
    (reported {|void one()
{
    void (*fp)(int) = f;
}
|} "copy-initialized");
  check "an assignment to a call result or a parenthesized name is not flagged"
    (not
       (reported
          {|void one(Slots& slots, bool ready)
{
    slots.at(0) = packet;
    if (ready) (value) = 1;
    if (full()) size = 0;
}
|}
          "copy-initialized"));
  check "every declarator of a multi-declarator statement is flagged"
    (count {|int i = 0, j = 1;
|} = 2);
  check "every for-init declarator is flagged"
    (count
       {|void one()
{
    for (int i = 0, n = size(); i < n; ++i) {
    }
}
|}
    = 2);
  check "a comma-operator assignment pair is not flagged"
    (count {|void one()
{
    x = 1, y = 2;
}
|} = 0);
  check "a defaulted special member with noexcept is not flagged"
    (not
       (reported
          {|struct NodePool
{
    NodePool(NodePool&&) noexcept = default;
    NodePool& operator=(NodePool&&) noexcept = default;
};
|}
          "copy-initialized"));
  check "an assignment whose right side compares is not flagged"
    (not
       (reported
          {|void one(Bytes& bytes, Chunk& chunk)
{
    clean = clean && byte == chunk.expected;
    matches = matches && held == chunk.byte;
}
|}
          "copy-initialized"));
  check "a namespace alias is not flagged"
    (not
       (reported {|namespace algo_detail = dreadstd::core::detail;
|}
          "copy-initialized"));
  check "a declaration after a namespace alias is still flagged"
    (reported
       {|namespace algo_detail = dreadstd::core::detail;

void one()
{
    int value = 0;
}
|}
       "copy-initialized");
  check "an enum forward declaration does not poison the next block"
    (reported
       {|enum Kind : int;

void one()
{
    int value = 0;
}
|}
       "copy-initialized");
  check "an enum forward declaration alone is clean"
    (clean {|enum Kind : int;
|});
  check "the violation carries a structural header-scope flag"
    (match analyse {|int x = 0;
|} with
    | [ { Style.header; _ } ] -> header
    | _ -> false);
  check "a using-rule violation is not marked header-scope"
    (match Style.analyse ~path:"x.hpp" ~text:{|using namespace std;
|} with
    | [ violation ] -> not violation.Style.header
    | _ -> false);
  (* reinterpret_cast is gated outside its allowlist. Given a source path,
     when the text uses reinterpret_cast, then it is flagged unless the path
     is the byte_cast header, the arch layer, tests or bench. *)
  check "reinterpret_cast in a shipped header is flagged"
    (reported ~path:"dreadstd/include/dreadstd/net/wire.hpp"
       {|void f(u8* p)
{
    auto* q = reinterpret_cast<u32*>(p);
}
|}
       "reinterpret_cast");
  check "reinterpret_cast in kernel boot is flagged"
    (reported ~path:"dreados/kernel/boot/main.cpp"
       {|void f(void* p)
{
    auto* q = reinterpret_cast<Frame*>(p);
}
|}
       "reinterpret_cast");
  check "reinterpret_cast in a comment or string is not flagged"
    (not
       (reported ~path:"dreadstd/include/dreadstd/net/wire.hpp"
          {|// reinterpret_cast<int>(p) is not allowed here
void f()
{
    sink("reinterpret_cast<int>(p)");
}
|}
          "reinterpret_cast"));
  check "reinterpret_cast is allowed in byte_cast.hpp"
    (not
       (reported ~path:"dreadstd/include/dreadstd/core/byte_cast.hpp"
          {|template <typename To, typename From>
To bit_cast(From value)
{
    return __builtin_bit_cast(To, reinterpret_cast<int>(0), value);
}
|}
          "reinterpret_cast"));
  check "reinterpret_cast is allowed in the arch layer, tests and bench"
    (List.for_all
       (fun path ->
         not
           (reported ~path
              {|void f(void* p)
{
    auto* q = reinterpret_cast<Frame*>(p);
}
|}
              "reinterpret_cast"))
       [
         "dreados/kernel/arch/x86_64/io.cpp";
         "dreadstd/tests/test_x.cpp";
         "dreados/tests/host/test_x.cpp";
         "dreadstd/bench/tsc_bench.cpp";
       ]);
  check "a reinterpret mention without a template angle is not flagged"
    (not
       (reported ~path:"dreadstd/include/dreadstd/net/wire.hpp"
          {|void f()
{
    sink("reinterpret_cast");
}
|}
          "reinterpret_cast"));
  (* A numeric literal carries its type: a static_cast on an integer literal
     with one of the integer aliases as the target is a finding, because
     T{literal} does the same conversion or proves it invalid. *)
  check "a static_cast on a decimal literal is flagged"
    (reported {|u8 value{static_cast<u8>(255)};
|} "literal");
  check "a static_cast on a hex literal is flagged"
    (reported {|u16 value{static_cast<u16>(0x8000)};
|} "literal");
  check "every integer alias target is flagged"
    (List.for_all
       (fun target ->
         reported
           (Printf.sprintf {|usize a{static_cast<%s>(1)};
|} target)
           "literal")
       [
         "u8"; "u16"; "u32"; "u64"; "usize"; "i8"; "i16"; "i32"; "i64"; "isize";
       ]);
  check "a negative literal operand is flagged"
    (reported {|u64 value{static_cast<u64>(-1)};
|} "literal");
  check "a digit-separated literal operand is flagged"
    (reported {|usize value{static_cast<usize>(0xFFFF'FFFF'FFFF'FFFFull)};
|}
       "literal");
  check "a static_cast on a literal in a comment or string is not flagged"
    (not
       (reported
          {|// static_cast<u8>(255) in a comment
void f()
{
    sink("static_cast<u8>(255)");
}
|}
          "literal"));
  check "a cast with an expression operand is not flagged"
    (not (reported {|u8 value{static_cast<u8>(3 + index)};
|} "literal"));
  check "a cast with an identifier operand is not flagged"
    (not (reported {|u8 value{static_cast<u8>(count)};
|} "literal"));
  check "a char, bool or pointer target is not flagged"
    (not
       (reported
          {|char a{static_cast<char>(0x80)};
bool b{static_cast<bool>(0)};
void* p{static_cast<void*>(0)};
|}
          "literal"));
  check "the literal-cast rule applies to headers"
    (match
       Style.analyse ~path:"x.hpp" ~text:{|u8 value{static_cast<u8>(255)};
|}
     with
    | [ { Style.header; _ } ] -> header
    | _ -> false);
  let root = temp_dir "style-exit" in
  mkdir_p (Filename.concat root "dreadstd");
  write_file (Filename.concat root "dread") "\n";
  write_file (Filename.concat root "CMakeLists.txt") "\n";
  let source = Filename.concat root "dreadstd/a.cpp" in
  write_file source
    {|using dreadstd::u32;

void one()
{
    u32 value{0};
}
void two()
{
    u32 other{0};
}
|};
  equal_int "a clean temporary tree exits 0" 0
    (quietly (fun () -> Style.command_in ~root []));
  write_file source {|void one()
{
    dreadstd::u32 value = 0;
}
|};
  equal_int "a qualified use site makes style exit 1" 1
    (quietly (fun () -> Style.command_in ~root []));
  write_file source {|void one()
{
    u32 value{0};
}
|};
  (* Given a tree with a clean .cpp and a copy-initialized declaration in a
     .hpp, when style runs, then the header is scanned and it exits 1. *)
  let header = Filename.concat root "dreadstd/b.hpp" in
  write_file header {|struct Packet
{
    int length = 0;
};
|};
  equal_int "a header with a copy-init declaration exits 1" 1
    (quietly (fun () -> Style.command_in ~root []));
  (* Given the same declaration under third_party/, when style runs, then the
     directory is skipped and it exits 0. *)
  write_file header {|struct Packet
{
    int length{0};
};
|};
  mkdir_p (Filename.concat root "third_party");
  write_file
    (Filename.concat root "third_party/c.hpp")
    {|struct Packet
{
    int length = 0;
};
|};
  equal_int "third_party is skipped" 0
    (quietly (fun () -> Style.command_in ~root []));
  expect_error "an unknown style flag is a usage error" (fun () ->
      ignore (quietly (fun () -> Style.command_in ~root [ "--bogus" ])));
  remove_tree root

(* ------------------------------------------------------------------ *)
(* YAML config: the OCaml port delegates parsing to ocaml-yaml, so the
   observable surface is Qemu.defaults, which reads qemu.memory and
   qemu.smp. The synthetic roots run in forked children before this process
   forces Tree.root or Qemu's config cache. *)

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

let write_all descriptor bytes =
  let total = Bytes.length bytes in
  let rec loop sent =
    if sent < total then
      match Unix.write descriptor bytes sent (total - sent) with
      | 0 -> ()
      | written -> loop (sent + written)
  in
  loop 0

let in_temp_root config_text thunk =
  let root = temp_dir "yaml" in
  write_file (Filename.concat root "dread") "\n";
  write_file (Filename.concat root "CMakeLists.txt") "\n";
  write_file (Filename.concat root "dread.yaml") config_text;
  let read_fd, write_fd = Unix.pipe () in
  match Unix.fork () with
  | 0 ->
      Unix.close read_fd;
      Unix.putenv "DREAD_ROOT" root;
      let result =
        try thunk () with
        | Error.Tool_error (_, message) -> "error:" ^ message
        | exn -> "exception:" ^ Printexc.to_string exn
      in
      write_all write_fd (Bytes.of_string result);
      Unix.close write_fd;
      Unix._exit 0
  | pid ->
      Unix.close write_fd;
      let result = read_all read_fd in
      Unix.close read_fd;
      (match Unix.waitpid [] pid with
      | _ -> ()
      | exception Unix.Unix_error _ -> ());
      remove_tree root;
      result

let config_with ?(extra = "") memory smp =
  Printf.sprintf
    "# the host half\n\
     ci:\n\
    \  vms: 1\n\
    \  smp: 8\n\
     qemu:\n\
    \  memory: %s\n\
    \  smp: %s\n\
     %s"
    memory smp extra

let defaults_text thunk =
  match thunk () with
  | boot -> Printf.sprintf "%d|%s" boot.Qemu.smp boot.Qemu.mem
  | exception Error.Tool_error (_, message) -> "error:" ^ message
  | exception exn -> "exception:" ^ Printexc.to_string exn

let yaml_config () =
  let nested =
    in_temp_root (config_with "2G" "4") (fun () ->
        defaults_text (fun () -> Qemu.defaults ()))
  in
  equal_string "a nested integer parses" "4|2G" nested;
  let unquoted =
    in_temp_root (config_with "2G" "4") (fun () ->
        defaults_text (fun () -> Qemu.defaults ()))
  in
  equal_string "an unquoted scalar stays a string" "4|2G" unquoted;
  let quoted =
    in_temp_root (config_with "\"1G\"" "4") (fun () ->
        defaults_text (fun () -> Qemu.defaults ()))
  in
  equal_string "a quoted scalar loses its quotes" "4|1G" quoted;
  let colon =
    in_temp_root (config_with "\"http://127.0.0.1:8080\"" "4") (fun () ->
        defaults_text (fun () -> Qemu.defaults ()))
  in
  equal_string "a colon inside a value is not a separator"
    "4|http://127.0.0.1:8080" colon;
  let sections =
    in_temp_root (config_with "2G" "4") (fun () ->
        defaults_text (fun () -> Qemu.defaults ()))
  in
  equal_string "sections do not collide" "4|2G" sections;
  let missing =
    in_temp_root "ci:\n  vms: 1\nqemu:\n  smp: 4\n" (fun () ->
        defaults_text (fun () -> Qemu.defaults ()))
  in
  check "a missing key is an error"
    (String.starts_with ~prefix:"error:" missing);
  let absent =
    in_temp_root "qemu:\n  memory: 2G\n" (fun () ->
        defaults_text (fun () -> Qemu.defaults ()))
  in
  check "an absent key is absent"
    (String.starts_with ~prefix:"error:" absent
    && Text.contains absent "qemu.smp");
  let scalar_section =
    in_temp_root "qemu: 4\n" (fun () ->
        defaults_text (fun () -> Qemu.defaults ()))
  in
  check "a section is not a scalar"
    (String.starts_with ~prefix:"error:" scalar_section
    && Text.contains scalar_section "scalar");
  let non_integer =
    in_temp_root (config_with "2G" "fast") (fun () ->
        defaults_text (fun () -> Qemu.defaults ()))
  in
  check "a non-integer is rejected by integer()"
    (String.starts_with ~prefix:"error:" non_integer);
  let shipped = Qemu.defaults () in
  check "the shipped config names guest RAM" (shipped.Qemu.mem <> "");
  check "the shipped config names the QEMU binary"
    (match Qemu.boot_argv shipped with
    | binary :: _ -> binary <> ""
    | [] -> false);
  check "the shipped config names the boot vCPUs" (shipped.Qemu.smp > 0);
  equal_int "the boot vCPUs come from qemu.smp" 4 shipped.Qemu.smp;
  equal_string "the boot memory comes from qemu.memory" "2G" shipped.Qemu.mem

(* ------------------------------------------------------------------ *)
(* Frozen golden fixtures, compared against the in-process dispatch. *)

type case = {
  name : string;
  argv : string list;
  norm_out : string -> string;
  norm_err : string -> string;
  skip : string option;
  (* A case with a root runs the built binary under that throwaway
     [DREAD_ROOT], as the repro cases do; [None] runs it in process. *)
  root : string option;
}

let capture_dispatch dispatch argv =
  let out_path = Filename.temp_file "dread-selftest-out" "" in
  let err_path = Filename.temp_file "dread-selftest-err" "" in
  let out_fd = Unix.openfile out_path [ Unix.O_TRUNC; Unix.O_WRONLY ] 0o600 in
  let err_fd = Unix.openfile err_path [ Unix.O_TRUNC; Unix.O_WRONLY ] 0o600 in
  flush stdout;
  flush stderr;
  let saved_out = Unix.dup Unix.stdout in
  let saved_err = Unix.dup Unix.stderr in
  Unix.dup2 out_fd Unix.stdout;
  Unix.dup2 err_fd Unix.stderr;
  Unix.close out_fd;
  Unix.close err_fd;
  let code =
    try dispatch argv with
    | Error.Tool_error (code, message) ->
        Printf.eprintf "dread: %s\n" message;
        Error.to_int code
    | exn ->
        Printf.eprintf "dread: internal error: %s\n" (Printexc.to_string exn);
        Error.to_int Error.Usage
  in
  flush stdout;
  flush stderr;
  Unix.dup2 saved_out Unix.stdout;
  Unix.dup2 saved_err Unix.stderr;
  Unix.close saved_out;
  Unix.close saved_err;
  let out = Text.read_file out_path in
  let err = Text.read_file err_path in
  (try Sys.remove out_path with Sys_error _ -> ());
  (try Sys.remove err_path with Sys_error _ -> ());
  (code, out, err)

let first_line_difference expected actual =
  let rec walk number left right =
    match (left, right) with
    | x :: xs, y :: ys when x = y -> walk (number + 1) xs ys
    | x :: _, y :: _ -> Some (number, x, y)
    | x :: _, [] -> Some (number, x, "<missing line>")
    | [], y :: _ -> Some (number, "<missing line>", y)
    | [], [] -> None
  in
  walk 1 (Text.split_lines expected) (Text.split_lines actual)

let equal_text name expected actual =
  incr checks;
  if expected <> actual then
    match first_line_difference expected actual with
    | Some (line, expected_line, actual_line) ->
        fail name
          (Printf.sprintf "line %d: expected %S, got %S" line expected_line
             actual_line)
    | None -> fail name "outputs differ"

let normalise_toolchain text =
  (* Approved port difference: the frozen `version` capture names the clang
     that built the C++ binary; the OCaml port names its own compiler. Only the
     second line is normalised. *)
  match Text.find_sub text "\n" 0 with
  | None -> text
  | Some first -> (
      let from = first + 1 in
      match Text.find_sub text "\n" from with
      | None -> String.sub text 0 from ^ "<toolchain>"
      | Some second ->
          String.sub text 0 from ^ "<toolchain>"
          ^ String.sub text second (String.length text - second))

let normalise_gates_table text =
  (* The state column and the detail continuation line are derived from what is
     on disk and from build/gates/*.status, so a different checkout changes
     them. Keep the tier names, their order and the static claim text; collapse
     the state field (and its padding) and drop the detail lines. *)
  Text.split_lines text
  |> List.filter (fun line -> line = "" || line.[0] <> ' ')
  |> List.map (fun line ->
      let length = String.length line in
      let rec skip_name index =
        if index < length && line.[index] <> ' ' then skip_name (index + 1)
        else index
      in
      let name_end = skip_name 0 in
      let rec skip_space index =
        if index < length && line.[index] = ' ' then skip_space (index + 1)
        else index
      in
      let first_space = skip_space name_end in
      let rec skip_state index =
        if index < length && line.[index] <> ' ' then skip_state (index + 1)
        else index
      in
      let state_end = skip_state first_space in
      let rest_start = skip_space state_end in
      if first_space = state_end then line
      else
        String.sub line 0 name_end ^ " <state> "
        ^ String.sub line rest_start (length - rest_start))
  |> String.concat "\n"

let normalise_gates_markdown text =
  (* Same rule as the plain table: keep the tier and claim columns, normalise
     the state and detail cells. *)
  let normalise_line line =
    if String.length line > 0 && line.[0] = '|' then
      let fields = String.split_on_char '|' line in
      match fields with
      | "" :: tier :: _state :: claim :: _detail :: rest ->
          String.concat "|"
            ([ ""; tier; " <state> "; claim; " <detail> " ] @ rest)
      | _ -> line
    else line
  in
  String.concat "\n" (List.map normalise_line (Text.split_lines text))

let normalise_strict text =
  (* The strict warning is present exactly when some tier is not PASS, which is
     tree state, not harness behaviour. *)
  Text.replace_all text
    "strict: at least one tier proved nothing (SKIP/PENDING/FAIL)" "<strict>"

(* The gates table's exit code is a function of what is recorded under
   [build/gates], so a fixture that read this checkout's directory would fail
   whenever another gate left a FAIL behind. Each gates fixture instead runs
   the built binary in a throwaway root whose probes and recorded states are
   fixed: exactly two tiers are present, every other tier is absent, and the
   budget tier's record supplies the SKIP or FAIL cell. *)
let gates_fixture_root budgets =
  let root =
    temp_dir (match budgets with `Skip -> "gates" | `Fail -> "gates-fail")
  in
  let write relative text =
    let path = Filename.concat root relative in
    mkdir_p (Filename.dirname path);
    write_file path text
  in
  write "dreadtools/lib/fixture.ml" "";
  write "dreados/tests/budgets/one.txt" "a = 1\n";
  write "dreadstd/justfile" "";
  write "build/gates/harness.status" "status=PASS\ndetail=gate passed\n";
  write "build/gates/budgets.status"
    (match budgets with
    | `Skip ->
        "status=SKIP\ndetail=the budget tier is not run in this fixture\n"
    | `Fail -> "status=FAIL\ndetail=exit status 1\n");
  root

let fixtures root gates_root gates_fail_root =
  let exact text = text in
  let gates_out = normalise_gates_table in
  let markdown_out = normalise_gates_markdown in
  let toolchain text = normalise_toolchain text in
  let workflows =
    if Sys.file_exists (Filename.concat root ".forgejo/workflows") then
      Some
        ".forgejo/workflows exists in this checkout, so workflows does not \
         return 78"
    else None
  in
  [
    {
      name = "gates_status";
      argv = [ "gates"; "status" ];
      norm_out = gates_out;
      norm_err = exact;
      skip = None;
      root = Some gates_root;
    };
    {
      name = "gates_status_markdown";
      argv = [ "gates"; "status"; "--markdown" ];
      norm_out = markdown_out;
      norm_err = exact;
      skip = None;
      root = Some gates_root;
    };
    {
      name = "gates_status_strict";
      argv = [ "gates"; "status"; "--strict" ];
      norm_out = gates_out;
      norm_err = normalise_strict;
      skip = None;
      root = Some gates_root;
    };
    {
      (* A recorded FAIL makes [status] exit 1 by rule, so the FAIL cell lives
         in its own frozen set instead of the 0-exit one above. *)
      name = "gates_status_fail";
      argv = [ "gates"; "status" ];
      norm_out = gates_out;
      norm_err = exact;
      skip = None;
      root = Some gates_fail_root;
    };
    {
      name = "budgets_check";
      argv = [ "budgets"; "--check" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "workflows";
      argv = [ "workflows" ];
      norm_out = exact;
      norm_err = exact;
      skip = workflows;
      root = None;
    };
    {
      name = "version";
      argv = [ "version" ];
      norm_out = toolchain;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "help";
      argv = [ "help" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "noargs";
      argv = [];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    (* dynamic/ argument-validation fixtures *)
    {
      name = "dynamic/qemu_noargs";
      argv = [ "qemu" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "dynamic/qemu_missing_value";
      argv = [ "qemu"; "--iso" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "dynamic/qemu_bad_flag";
      argv = [ "qemu"; "--bogus" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "dynamic/qemu_missing_iso";
      argv = [ "qemu"; "--iso"; "/nonexistent.iso" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "dynamic/qemu_bad_smp";
      argv = [ "qemu"; "--iso"; "a"; "--smp"; "x" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "dynamic/qemu_bad_exit_code";
      argv = [ "qemu"; "--exit-code"; "x"; "--iso"; "a" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "dynamic/qemu_any_exit_ignores_bad_exit_code";
      argv = [ "qemu"; "--any-exit"; "--exit-code"; "x"; "--iso"; "/nope" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "dynamic/qemu_bad_timeout";
      argv = [ "qemu"; "--iso"; "/nope"; "--timeout"; "x" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "dynamic/bench_noargs";
      argv = [ "bench" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "dynamic/bench_bad_gate";
      argv = [ "bench"; "--gate"; "nope" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "dynamic/bench_missing_iso";
      argv = [ "bench"; "--gate"; "shape"; "--iso"; "/nope" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "dynamic/netsock_noargs";
      argv = [ "netsock" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "dynamic/netsock_unknown_subcommand";
      argv = [ "netsock"; "foo" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "dynamic/netsock_inject_noargs";
      argv = [ "netsock"; "inject" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "dynamic/netsock_bad_endpoint";
      argv = [ "netsock"; "inject"; "--connect"; "bad" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "dynamic/netsock_bad_port";
      argv = [ "netsock"; "inject"; "--connect"; "host:0" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
    {
      name = "dynamic/netsock_refused";
      argv = [ "netsock"; "inject"; "--connect"; "127.0.0.1:1" ];
      norm_out = exact;
      norm_err = exact;
      skip = None;
      root = None;
    };
  ]

let golden dispatch run_self () =
  let root = Tree.root () in
  let directory = Filename.concat root "dreadtools/tests/golden" in
  let gates_root = gates_fixture_root `Skip in
  let gates_fail_root = gates_fixture_root `Fail in
  let cases = fixtures root gates_root gates_fail_root in
  Fun.protect
    ~finally:(fun () ->
      remove_tree gates_root;
      remove_tree gates_fail_root)
    (fun () ->
      List.iter
        (fun case ->
          let prefix = Filename.concat directory case.name in
          match case.skip with
          | Some reason ->
              incr skipped;
              Printf.printf "SKIP  %s: %s\n%!" case.name reason
          | None ->
              let status, out, err =
                match case.root with
                | Some fixture_root -> run_self fixture_root case.argv
                | None -> capture_dispatch dispatch case.argv
              in
              let expected_out =
                case.norm_out (Text.read_file (prefix ^ ".stdout"))
              in
              let expected_err =
                case.norm_err (Text.read_file (prefix ^ ".stderr"))
              in
              let expected_exit =
                int_of_string (String.trim (Text.read_file (prefix ^ ".exit")))
              in
              equal_text (case.name ^ " stdout") expected_out
                (case.norm_out out);
              equal_text (case.name ^ " stderr") expected_err
                (case.norm_err err);
              equal_int (case.name ^ " exit") expected_exit status)
        cases);
  (* Every frozen fixture must be mapped: an unmapped one would silently stop
     being checked. *)
  let mapped = List.map (fun case -> case.name ^ ".exit") cases in
  let rec discover directory relative =
    match Sys.readdir directory with
    | entries ->
        Array.iter
          (fun entry ->
            let path = Filename.concat directory entry in
            if Filename.check_suffix entry ".exit" then begin
              let name =
                if relative = "" then entry else relative ^ "/" ^ entry
              in
              if not (List.mem name mapped) then
                fail ("unmapped fixture " ^ name) "add an argv mapping"
            end
            else if
              Sys.file_exists path
              &&
                try (Unix.stat path).Unix.st_kind = Unix.S_DIR
                with Unix.Unix_error _ -> false
            then
              discover path
                (if relative = "" then entry else relative ^ "/" ^ entry))
          entries
    | exception Sys_error message -> fail "golden discovery" message
  in
  discover directory "";
  (* The normalisers turn [Tree.root ()] into [<root>], so a fixture holds the
     portable token. One that still embeds this checkout's absolute path would
     pass here and fail from any other path. *)
  let embedded = ref [] in
  let rec scan_root directory relative =
    match Sys.readdir directory with
    | entries ->
        Array.iter
          (fun entry ->
            let path = Filename.concat directory entry in
            let name =
              if relative = "" then entry else relative ^ "/" ^ entry
            in
            try
              if Sys.is_directory path then scan_root path name
              else if Text.contains (Text.read_file path) root then
                embedded := name :: !embedded
            with Sys_error _ -> ())
          entries
    | exception Sys_error message -> fail "golden portability" message
  in
  scan_root directory "";
  incr checks;
  match List.rev !embedded with
  | [] -> ()
  | names ->
      fail "golden fixtures embed this checkout's root"
        (String.concat ", " names)

(* ------------------------------------------------------------------ *)
(* Repro A-E: the regressions from review, run through the built binary in its
   own throwaway DREAD_ROOT so no shared state is touched. *)

let self_path () =
  match Unix.readlink "/proc/self/exe" with
  | path -> path
  | exception Unix.Unix_error _ ->
      let path = Sys.executable_name in
      if Filename.is_relative path then Filename.concat (Sys.getcwd ()) path
      else path

let status_code = function
  | Unix.WEXITED code -> code
  | Unix.WSIGNALED signal -> 128 + signal
  | Unix.WSTOPPED _ -> -1

let run_self root arguments =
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
      Unix.putenv "DREAD_ROOT" root;
      (try Unix.execv (self_path ()) (Array.of_list (self_path () :: arguments))
       with Unix.Unix_error _ -> ());
      Unix._exit 127
  | pid ->
      Unix.close out_write;
      Unix.close err_write;
      let out = read_all out_read in
      let err = read_all err_read in
      Unix.close out_read;
      Unix.close err_read;
      let status =
        match Unix.waitpid [] pid with
        | _, status -> status
        | exception Unix.Unix_error (Unix.EINTR, _, _) ->
            snd (Unix.waitpid [] pid)
      in
      (status_code status, out, err)

let repro_root name =
  let root = temp_dir ("repro-" ^ name) in
  mkdir_p (Filename.concat root "dreados/tests/budgets");
  mkdir_p (Filename.concat root "build/gates");
  write_file (Filename.concat root "dreados/tests/budgets/one.txt") "a = 1\n";
  write_file (Filename.concat root "dread") "\n";
  write_file (Filename.concat root "CMakeLists.txt") "\n";
  root

let state_detail path =
  Text.read_file path |> Text.split_lines
  |> List.find_opt (fun line -> String.starts_with ~prefix:"detail=" line)
  |> Option.map (fun line -> String.sub line 7 (String.length line - 7))
  |> Option.value ~default:""

let first_line text =
  match Text.split_lines text with first :: _ -> first | [] -> ""

let repro () =
  let signals = [ ("TERM", 143); ("KILL", 137); ("INT", 130); ("HUP", 129) ] in
  List.iter
    (fun (signal, expected) ->
      let root = repro_root ("a-" ^ signal) in
      let status, _, _ =
        run_self root
          [
            "gates";
            "run";
            "budgets";
            "--";
            "sh";
            "-c";
            "kill -" ^ signal ^ " $$";
          ]
      in
      equal_int ("A/" ^ signal ^ " exit") 1 status;
      equal_string
        ("A/" ^ signal ^ " detail")
        ("exit status " ^ string_of_int expected)
        (state_detail (Filename.concat root "build/gates/budgets.status"));
      if signal = "TERM" then begin
        let status, out, _ = run_self root [ "gates"; "status" ] in
        check "A recorded failure speaks"
          (status = 1 && Text.contains out "FAIL")
      end;
      remove_tree root)
    signals;
  let root = repro_root "b" in
  let budgets = Filename.concat root "dreados/tests/budgets" in
  write_file (Filename.concat budgets "two.txt") "b = 2\n";
  (try Unix.symlink "." (Filename.concat budgets "self")
   with Unix.Unix_error _ -> ());
  (try Unix.symlink "one.txt" (Filename.concat budgets "alias.txt")
   with Unix.Unix_error _ -> ());
  let budgets_status, budgets_out, _ = run_self root [ "budgets" ] in
  let status_status, _, _ = run_self root [ "gates"; "status" ] in
  equal_int "B/budgets exit" 0 budgets_status;
  equal_int "B/status exit" 0 status_status;
  check "B/file symlink indexed" (Text.contains budgets_out "alias.txt");
  check "B/directory symlink ignored" (not (Text.contains budgets_out "self/"));
  remove_tree root;
  let root = repro_root "c" in
  let unreadable =
    Filename.concat root "dreados/tests/budgets/zzz-unreadable"
  in
  mkdir_p unreadable;
  write_file (Filename.concat unreadable "x.txt") "hidden = 1\n";
  Unix.chmod unreadable 0o000;
  let status_status, _, _ = run_self root [ "gates"; "status" ] in
  let budgets_status, _, _ = run_self root [ "budgets" ] in
  Unix.chmod unreadable 0o700;
  equal_int "C/status exit" 0 status_status;
  equal_int "C/budgets exit" 0 budgets_status;
  remove_tree root;
  let root = repro_root "d" in
  let status, out, _ =
    run_self root
      [ "gates"; "run"; "budgets"; "--"; "sh"; "-c"; "echo CHILD-OUT" ]
  in
  equal_int "D/exit" 0 status;
  equal_string "D/child output first" "CHILD-OUT" (first_line out);
  remove_tree root;
  (* E: a compile database that names assembly is not a clang-tidy unit, so
     `dread selftest` guards the regression on its own. *)
  equal_string "E/assembly ignored" "/a/b.cpp"
    (match
       Tidy.units "[{\"file\": \"/a/entry.S\"}, {\"file\": \"/a/b.cpp\"}]"
     with
    | [ unit ] -> unit
    | _ -> "");
  check "E/assembly-only database has no units"
    (Tidy.units "[{\"file\": \"/a/entry.S\"}]" = [])

(* ------------------------------------------------------------------ *)
(* Entry point. *)

let shell_helpers () =
  let capture command = (Proc.capture command).Proc.status in
  let plan =
    Proc.capture [ "bash"; "dreadtools/tools/boot-matrix.sh"; "--plan" ]
  in
  equal_int "boot-matrix --plan exits 0" 0 plan.Proc.status;
  let lines =
    Text.split_lines plan.Proc.output |> List.filter (fun line -> line <> "")
  in
  equal_int "boot-matrix --plan prints 2 lines" 2 (List.length lines);
  let first = match lines with line :: _ -> line | [] -> "" in
  check "boot-matrix plan names debug and smoke"
    (Text.contains first "debug" && Text.contains first "smoke");
  check "boot-matrix plan ends with the debug-smoke ISO"
    (String.ends_with ~suffix:"build/iso/debug-smoke.iso" first);
  equal_int "boot-matrix rejects a bad preset" 2
    (capture
       [
         "env";
         "DREAD_MATRIX_PRESETS=Debug";
         "bash";
         "dreadtools/tools/boot-matrix.sh";
         "--plan";
       ]);
  equal_int "artifacts.sh with no argument is a usage error" 2
    (capture [ "bash"; "dreados/tools/artifacts.sh" ]);
  equal_int "artifacts.sh with a missing image is a missing prerequisite" 78
    (capture [ "bash"; "dreados/tools/artifacts.sh"; "/nonexistent" ]);
  equal_int "fmt.sh rejects an unknown flag" 2
    (capture [ "bash"; "dreadtools/tools/fmt.sh"; "--bogus" ])

let bootgen_checks () =
  (* Determinism: the same table renders the same bytes, twice. *)
  let hpp_once = Bootgen.render_requests_hpp () in
  let cpp_once = Bootgen.render_requests_cpp () in
  let ld_once = Bootgen.render_linker_ld () in
  let conf_once = Bootgen.render_limine_conf () in
  check "the hpp render is deterministic"
    (Bootgen.render_requests_hpp () = hpp_once);
  check "the cpp render is deterministic"
    (Bootgen.render_requests_cpp () = cpp_once);
  check "the linker script render is deterministic"
    (Bootgen.render_linker_ld () = ld_once);
  check "the conf render is deterministic"
    (Bootgen.render_limine_conf () = conf_once);
  List.iter
    (fun text ->
      check "the render ends with one LF"
        (String.length text > 1
        && text.[String.length text - 1] = '\n'
        && text.[String.length text - 2] <> '\n'))
    [ hpp_once; cpp_once; ld_once; conf_once ];
  List.iter
    (fun emitter ->
      let name = (emitter : Bootgen.emitter).Bootgen.name in
      let path = (emitter : Bootgen.emitter).Bootgen.relative_path in
      let text = (emitter : Bootgen.emitter).Bootgen.render () in
      let head = Bootgen.banner path in
      equal_string
        (name ^ " starts with the banner")
        head
        (String.sub text 0 (String.length head)))
    Bootgen.emitters;
  check "no render embeds an absolute path"
    (not
       (List.exists
          (fun text ->
            Text.contains text "/home/" || Text.contains text "/nix/store/")
          [ hpp_once; cpp_once; ld_once; conf_once ]));
  check "the request table seeds the briefed requests"
    (List.for_all
       (fun accessor ->
         List.exists
           (fun request -> request.Bootgen.accessor = accessor)
           Bootgen.requests)
       [ "cmdline"; "hhdm_offset"; "memmap" ]);
  check "every request names a limine macro"
    (List.for_all
       (fun request ->
         Text.contains
           (Bootgen.render_requests_cpp ())
           request.Bootgen.request_id_macro)
       Bootgen.requests);
  check "stack size is not a request"
    (not
       (List.exists
          (fun request ->
            Text.contains request.Bootgen.request_type "stack_size")
          Bootgen.requests));
  let conf = conf_once in
  check "the conf matches the mkiso.sh table"
    (Text.contains conf "timeout: 0\n/DreadheadOS\n    protocol: limine\n");
  check "the linker script keeps the image base"
    (Text.contains ld_once ". = 0xffffffff80000000;");
  check "the linker script keeps the entry"
    (Text.contains ld_once "ENTRY(_start)");
  check "the limine sections are data-bound and KEEP-pinned"
    (Text.contains ld_once
       "    .limine_requests : ALIGN(8)\n\
       \    {\n\
       \        KEEP(*(.limine_requests))\n\
       \    } :data")

let text_checks () =
  let find = Text.find_sub in
  check "find_sub finds at the start" (find "abcabc" "abc" 0 = Some 0);
  check "find_sub finds after an offset" (find "abcabc" "abc" 1 = Some 3);
  check "find_sub skips a partial match" (find "aab" "ab" 0 = Some 1);
  check "find_sub misses" (find "abc" "cab" 0 = None);
  check "find_sub from past the last match" (find "abcabc" "abc" 4 = None);
  check "find_sub empty needle at an offset" (find "abc" "" 2 = Some 2);
  check "find_sub empty needle at the end" (find "abc" "" 3 = Some 3);
  check "find_sub empty needle past the end" (find "abc" "" 4 = None);
  check "find_sub needle longer than the text" (find "ab" "abc" 0 = None);
  check "find_sub from the end with a needle" (find "abc" "a" 3 = None);
  check "contains finds a needle" (Text.contains "a::b" "::");
  check "contains misses a needle" (not (Text.contains "a::b" ";;"));
  check "contains an empty needle" (Text.contains "abc" "");
  equal_int "count_sub counts non-overlapping matches" 2
    (Text.count_sub "a::b::c" "::");
  equal_int "count_sub with no match" 0 (Text.count_sub "abc" "::");
  equal_int "count_sub with an empty needle" 0 (Text.count_sub "abc" "");
  equal_string "replace_all replaces every match" "a-b-c"
    (Text.replace_all "a::b::c" "::" "-");
  equal_string "replace_all with no match" "abc"
    (Text.replace_all "abc" "::" "-");
  equal_string "replace_all with an empty needle" "abc"
    (Text.replace_all "abc" "" "-");
  equal_string "trim removes padding" "a b" (Text.trim " \t\ra b\r\t ");
  equal_string "trim all whitespace" "" (Text.trim " \t\r ");
  equal_string "trim empty" "" (Text.trim "");
  equal_string "trim keeps newlines" "\na\n" (Text.trim "\na\n");
  check "split_lines is an exact split"
    (Text.split_lines "a\nb\n" = [ "a"; "b"; "" ]);
  check "split_lines of the empty string" (Text.split_lines "" = [ "" ]);
  check "split_lines without a trailing newline"
    (Text.split_lines "a\nb" = [ "a"; "b" ]);
  check "lines drops one trailing empty" (Text.lines "a\nb\n" = [ "a"; "b" ]);
  check "lines of the empty string" (Text.lines "" = []);
  check "lines keeps an interior empty" (Text.lines "a\n\n" = [ "a"; "" ]);
  check "lines without a trailing newline" (Text.lines "a\nb" = [ "a"; "b" ]);
  check "find_sub empty text and needle" (find "" "" 0 = Some 0);
  check "find_sub rejects a negative offset"
    (match find "abc" "a" (-1) with
    | exception Invalid_argument _ -> true
    | _ -> false);
  equal_int "count_sub does not overlap" 1 (Text.count_sub "aaa" "aa");
  equal_string "replace_all does not rescan the replacement" "aa"
    (Text.replace_all "a" "a" "aa");
  check "lines of a lone newline" (Text.lines "\n" = [ "" ]);
  check "split_lines of a lone newline" (Text.split_lines "\n" = [ ""; "" ]);
  let root = temp_dir "text-read" in
  let missing = Filename.concat root "missing.txt" in
  check "read_file raises Sys_error on a missing path"
    (match Text.read_file missing with
    | exception Sys_error _ -> true
    | _ -> false);
  remove_tree root

let umbrella_checks () =
  (* Determinism: the same table renders the same bytes, twice. *)
  let once =
    List.map (fun emitter -> emitter.Umbrella.render ()) Umbrella.emitters
  in
  check "the umbrella render is deterministic"
    (List.map (fun emitter -> emitter.Umbrella.render ()) Umbrella.emitters
    = once);
  List.iter
    (fun text ->
      check "the render ends with one LF"
        (String.length text > 1
        && text.[String.length text - 1] = '\n'
        && text.[String.length text - 2] <> '\n'))
    once;
  List.iter
    (fun emitter ->
      let text = emitter.Umbrella.render () in
      let head = Umbrella.banner emitter.Umbrella.relative_path in
      equal_string
        (emitter.Umbrella.name ^ " starts with the banner")
        head
        (String.sub text 0 (String.length head)))
    Umbrella.emitters;
  check "every emitter names its own tree"
    (List.for_all2
       (fun emitter path -> Text.contains emitter.Umbrella.relative_path path)
       Umbrella.emitters
       [
         "dreados/tests/umbrella/umbrella_host.cpp";
         "dreados/tests/umbrella/umbrella_kernel.cpp";
       ]);
  List.iter
    (fun header ->
      check
        ("the umbrella includes " ^ header)
        (List.for_all
           (fun text -> Text.contains text ("#include <" ^ header ^ ">"))
           once))
    [
      "dreadstd/txt/format.hpp";
      "dreadstd/mm/mempool.hpp";
      "dreadstd/sync/irq.hpp";
      "dreadstd/net/endpoint.hpp";
    ];
  check "the umbrella instantiates the main templates"
    (List.for_all
       (fun text ->
         Text.contains text "core::sort"
         && Text.contains text "namespace dreadstd"
         && Text.contains text "instantiate"
         && List.for_all
              (fun line ->
                (not (Text.contains line "dreadstd::"))
                || String.starts_with ~prefix:"namespace" (String.trim line))
              (Text.lines text))
       once);
  check "the umbrella keeps only non-prelude using declarations"
    (List.for_all
       (fun text ->
         (not (Text.contains text "using core::Array;"))
         && (not (Text.contains text "using core::u32;"))
         && Text.contains text "using core::StrView;")
       once);
  check "no render embeds an absolute path"
    (not
       (List.exists
          (fun text ->
            Text.contains text "/home/" || Text.contains text "/nix/store/")
          once))

let unit_suites =
  [
    ("exit_codes", exit_codes);
    ("markers", markers);
    ("frames", frames);
    ("budgets", budgets);
    ("summaries", summaries);
    ("shape_gate", shape_gate);
    ("latency_gate", latency_gate);
    ("throughput", throughput);
    ("gate_states", gate_states);
    ("root_resolution", root_resolution);
    ("flag_parsing", flag_parsing);
    ("workflow_lint", workflow_lint);
    ("compile_database", compile_database);
    ("tidy_probe", tidy_probe);
    ("tidy_rewrite", tidy_rewrite);
    ("style", style_checks);
    ("yaml_config", yaml_config);
    ("process_helpers", process_helpers);
    ("shell_helpers", shell_helpers);
    ("text", text_checks);
    ("bootgen", bootgen_checks);
    ("umbrella", umbrella_checks);
  ]

let run dispatch _arguments =
  checks := 0;
  failures := 0;
  skipped := 0;
  (* The YAML cases need an unforced Tree.root in a forked child, so they run
     before anything resolves the real root. *)
  let before_yaml = !checks in
  (try yaml_config ()
   with exn -> fail "yaml_config" ("crashed: " ^ Printexc.to_string exn));
  let yaml_checks = !checks - before_yaml in
  List.iter
    (fun (name, suite) ->
      if name <> "yaml_config" then
        try suite ()
        with exn -> fail name ("crashed: " ^ Printexc.to_string exn))
    unit_suites;
  let unit_total = !checks in
  (* The unit suites' check count is asserted below; bump it whenever a suite
     grows, which is exactly the gate the C++ port used. *)
  if unit_total <> 315 then
    fail "unit check count"
      (Printf.sprintf "expected 315, got %d (yaml_config %d)" unit_total
         yaml_checks);
  (try golden dispatch run_self ()
   with exn -> fail "golden" ("crashed: " ^ Printexc.to_string exn));
  let parity_total = !checks - unit_total in
  (try repro () with exn -> fail "repro" ("crashed: " ^ Printexc.to_string exn));
  let repro_total = !checks - unit_total - parity_total in
  if !failures = 0 then begin
    Printf.printf
      "PASS  selftest: %d checks (%d unit, %d parity, %d repro, %d skipped)\n%!"
      !checks unit_total parity_total repro_total !skipped;
    0
  end
  else begin
    Printf.eprintf
      "FAIL  selftest: %d check(s) failed of %d (%d unit, %d parity, %d repro)\n\
       %!"
      !failures !checks unit_total parity_total repro_total;
    1
  end
