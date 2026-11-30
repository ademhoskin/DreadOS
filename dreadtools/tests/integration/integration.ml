(* Process-level integration suite. Every case runs the built `dread` binary as
   a child in an isolated [DREAD_ROOT] and asserts on its exit status and the
   text it wrote. The library-level checks live in `tests/selftest.ml` and the
   frozen captures in `tests/golden/`; this suite proves the wiring between the
   command dispatch, the filesystem and the spawned tools. *)

let binary = Sys.argv.(1)

type result = { status : int; stdout : string; stderr : string }

let rec mkdir_p path =
  if path = Filename.dirname path || Sys.file_exists path then ()
  else begin
    mkdir_p (Filename.dirname path);
    try Unix.mkdir path 0o755 with Unix.Unix_error (Unix.EEXIST, _, _) -> ()
  end

let write_file root relative contents =
  let path = Filename.concat root relative in
  mkdir_p (Filename.dirname path);
  Out_channel.with_open_bin path (fun channel ->
      Out_channel.output_string channel contents)

let rec remove_tree path =
  match Unix.lstat path with
  | stat when stat.Unix.st_kind = Unix.S_DIR -> (
      (try
         Array.iter
           (fun name -> remove_tree (Filename.concat path name))
           (Sys.readdir path)
       with Sys_error _ | Unix.Unix_error _ -> ());
      try Unix.rmdir path with Unix.Unix_error _ -> ())
  | _ -> ( try Unix.unlink path with Unix.Unix_error _ -> ())
  | exception Unix.Unix_error _ -> ()

let with_root body =
  let root = Filename.temp_dir "dread-integration-" "" in
  Fun.protect ~finally:(fun () -> remove_tree root) (fun () -> body root)

let environment root =
  let keep =
    Array.to_list (Unix.environment ())
    |> List.filter (fun entry ->
        (not (String.starts_with ~prefix:"DREAD_ROOT=" entry))
        && (not (String.starts_with ~prefix:"LC_ALL=" entry))
        && not (String.starts_with ~prefix:"LANG=" entry))
  in
  Array.of_list (("DREAD_ROOT=" ^ root) :: "LC_ALL=C" :: "LANG=C" :: keep)

let status_code = Proc.decode_wait_status

let invoke root arguments =
  let argv = Array.of_list (binary :: arguments) in
  let stdout_channel, stdin_channel, stderr_channel =
    Unix.open_process_args_full binary argv (environment root)
  in
  close_out stdin_channel;
  let stdout = In_channel.input_all stdout_channel in
  let stderr = In_channel.input_all stderr_channel in
  let status =
    status_code
      (Unix.close_process_full (stdout_channel, stdin_channel, stderr_channel))
  in
  { status; stdout; stderr }

let describe result =
  Printf.sprintf "exit %d\nstdout:\n%s\nstderr:\n%s" result.status result.stdout
    result.stderr

let check_exit expected result =
  if result.status <> expected then
    Alcotest.failf "expected exit %d, got %s" expected (describe result)

let check_contains label text needle =
  if not (Text.contains text needle) then
    Alcotest.failf "%s: missing %S in %S" label needle text

(* ------------------------------------------------------------------ *)
(* gates: run records a state, status renders it and require enforces it. *)

let gates_root root =
  write_file root "dreadtools/lib/fixture.ml" "let () = ()\n";
  write_file root "dreados/tests/budgets/one.txt" "shape_packets = 1\n"

let status_file root = Filename.concat root "build/gates/harness.status"

let check_gates () =
  with_root (fun root ->
      gates_root root;
      let failed =
        invoke root [ "gates"; "run"; "harness"; "--"; "sh"; "-c"; "exit 3" ]
      in
      check_exit 1 failed;
      check_contains "recorded failure"
        (Text.read_file (status_file root))
        "status=FAIL";
      check_exit 1 (invoke root [ "gates"; "status" ]);
      check_exit 1 (invoke root [ "gates"; "require"; "harness" ]);
      let passed =
        invoke root [ "gates"; "run"; "harness"; "--"; "sh"; "-c"; "exit 0" ]
      in
      check_exit 0 passed;
      check_contains "recorded pass"
        (Text.read_file (status_file root))
        "status=PASS";
      check_exit 0 (invoke root [ "gates"; "status" ]);
      check_exit 0 (invoke root [ "gates"; "require"; "harness" ]);
      let strict = invoke root [ "gates"; "status"; "--strict" ] in
      check_exit 1 strict;
      check_contains "strict message" strict.stderr "strict:")

(* ------------------------------------------------------------------ *)
(* budgets: every key is required and every line must parse. *)

let datapath =
  String.concat "\n"
    [
      "cycles_per_packet_64b = 201";
      "shape_packets = 10000";
      "allocations_per_packet = 0";
      "copies_per_packet = 0";
      "doorbells_max_per_burst = 32";
      "shape_cycles_per_packet = 0";
      "uapi_syscalls_per_packet = 0";
      "";
    ]

let check_budgets () =
  with_root (fun root ->
      write_file root "dreados/tests/budgets/datapath.txt" datapath;
      let complete = invoke root [ "budgets"; "--check" ] in
      check_exit 0 complete;
      check_contains "budgets pass" complete.stdout
        "PASS  budgets: 1 file(s) complete");
  with_root (fun root ->
      let missing =
        String.concat "\n"
          [
            "cycles_per_packet_64b = 201";
            "shape_packets = 10000";
            "allocations_per_packet = 0";
            "copies_per_packet = 0";
            "doorbells_max_per_burst = 32";
            "shape_cycles_per_packet = 0";
            "";
          ]
      in
      write_file root "dreados/tests/budgets/datapath.txt" missing;
      let result = invoke root [ "budgets"; "--check" ] in
      check_exit 1 result;
      check_contains "missing key" result.stderr "uapi_syscalls_per_packet");
  with_root (fun root ->
      write_file root "dreados/tests/budgets/datapath.txt"
        (datapath ^ "this is not a pair\n");
      let result = invoke root [ "budgets"; "--check" ] in
      check_exit 1 result;
      check_contains "malformed line" result.stderr "expected 'key = value'")

(* ------------------------------------------------------------------ *)
(* workflows: recipes resolve through `just --summary`, jobs need the keys
   the linter requires, and a tree with no workflows is a missing tier. *)

let workflow ~timeout ~recipe =
  String.concat "\n"
    ([ "jobs:"; "  build:"; "    runs-on: ubuntu-latest" ]
    @ (if timeout then [ "    timeout-minutes: 5" ] else [])
    @ [ "    steps:"; "      - run: " ^ recipe; "" ])

let workflow_root root ~timeout ~recipe =
  write_file root "justfile" "check:\n\ttrue\n";
  write_file root ".forgejo/workflows/ci.yml" (workflow ~timeout ~recipe)

let check_workflows () =
  with_root (fun root ->
      workflow_root root ~timeout:true ~recipe:"just check";
      let result = invoke root [ "workflows" ] in
      check_exit 0 result;
      check_contains "workflows pass" result.stdout "PASS  workflows: 1 file(s)");
  with_root (fun root ->
      workflow_root root ~timeout:true ~recipe:"just dropped";
      let result = invoke root [ "workflows" ] in
      check_exit 1 result;
      check_contains "unknown recipe" result.stderr "dropped");
  with_root (fun root ->
      workflow_root root ~timeout:false ~recipe:"just check";
      let result = invoke root [ "workflows" ] in
      check_exit 1 result;
      check_contains "missing timeout" result.stderr "timeout-minutes");
  with_root (fun root ->
      write_file root "justfile" "check:\n\ttrue\n";
      let result = invoke root [ "workflows" ] in
      check_exit 78 result;
      check_contains "no workflows" result.stderr "has no workflow files")

(* ------------------------------------------------------------------ *)
(* style: a clean tree passes, a qualified use fails on stdout. *)

let check_style () =
  with_root (fun root ->
      write_file root "dreadstd/a.cpp" "int main() { return 0; }\n";
      let result = invoke root [ "style" ] in
      check_exit 0 result;
      check_contains "style pass" result.stdout "PASS  style: 1 file(s)");
  with_root (fun root ->
      write_file root "dreadstd/a.cpp" "dreadstd::u32 width = 0;\n";
      let result = invoke root [ "style" ] in
      check_exit 1 result;
      check_contains "qualified use" result.stdout "qualified use of dreadstd::")

(* ------------------------------------------------------------------ *)
(* tidy: a real clang-tidy run over a generated compile database, then the
   assembly-only database that has no translation units to lint. *)

let database root file command =
  Printf.sprintf
    "[{\"directory\": \"%s/build/debug\", \"file\": \"%s/%s\", \"command\": \
     \"%s\"}]\n"
    root root file command

let database_of root directory files =
  let entry file =
    Printf.sprintf
      "{\"directory\": \"%s/%s\", \"file\": \"%s/%s\", \"command\": \"clang++ \
       -std=c++23 -c %s/%s -o /dev/null\"}"
      root directory root file root file
  in
  "[" ^ String.concat ", " (List.map entry files) ^ "]\n"

let check_tidy () =
  with_root (fun root ->
      write_file root "src/good.cpp" "int main() { return 0; }\n";
      write_file root ".clang-tidy" "Checks: \"-*,bugprone-*\"\n";
      let path = Filename.concat root "build/debug/compile_commands.json" in
      write_file root "build/debug/compile_commands.json"
        (database root "src/good.cpp"
           (Printf.sprintf "clang++ -std=c++23 -c %s/src/good.cpp -o /dev/null"
              root));
      let result = invoke root [ "tidy"; "--compile-commands"; path ] in
      if result.status <> 0 then
        Alcotest.failf "tidy failed (is clang-tidy in the devshell?)\n%s"
          (describe result);
      check_contains "tidy pass" result.stdout "1 database, 1 unit");
  (* Two databases: a repeated --compile-commands lints their union, and the
     file both databases name is linted once. *)
  with_root (fun root ->
      write_file root "src/shared.cpp" "int main() { return 0; }\n";
      write_file root "src/host_only.cpp" "int host_only() { return 0; }\n";
      write_file root ".clang-tidy" "Checks: \"-*,bugprone-*\"\n";
      let debug = Filename.concat root "build/debug/compile_commands.json" in
      write_file root "build/debug/compile_commands.json"
        (database_of root "build/debug" [ "src/shared.cpp" ]);
      let host = Filename.concat root "build/host/compile_commands.json" in
      write_file root "build/host/compile_commands.json"
        (database_of root "build/host"
           [ "src/shared.cpp"; "src/host_only.cpp" ]);
      let result =
        invoke root
          [ "tidy"; "--compile-commands"; debug; "--compile-commands"; host ]
      in
      if result.status <> 0 then
        Alcotest.failf "tidy failed (is clang-tidy in the devshell?)\n%s"
          (describe result);
      check_contains "the union is deduplicated" result.stdout
        "2 databases, 2 units");
  (* One database absent: the present one is still linted. *)
  with_root (fun root ->
      write_file root "src/good.cpp" "int main() { return 0; }\n";
      write_file root ".clang-tidy" "Checks: \"-*,bugprone-*\"\n";
      let debug = Filename.concat root "build/debug/compile_commands.json" in
      write_file root "build/debug/compile_commands.json"
        (database_of root "build/debug" [ "src/good.cpp" ]);
      let host = Filename.concat root "build/host/compile_commands.json" in
      let result =
        invoke root
          [ "tidy"; "--compile-commands"; debug; "--compile-commands"; host ]
      in
      if result.status <> 0 then
        Alcotest.failf "tidy failed (is clang-tidy in the devshell?)\n%s"
          (describe result);
      check_contains "the present database is linted" result.stdout
        "1 database, 1 unit");
  (* Every database absent: SKIP, exit 0. *)
  with_root (fun root ->
      let debug = Filename.concat root "build/debug/compile_commands.json" in
      let host = Filename.concat root "build/host/compile_commands.json" in
      let result =
        invoke root
          [ "tidy"; "--compile-commands"; debug; "--compile-commands"; host ]
      in
      check_exit 0 result;
      check_contains "all absent skips" result.stdout "no compile database");
  with_root (fun root ->
      write_file root "src/entry.S" "nop\n";
      let path = Filename.concat root "build/debug/compile_commands.json" in
      write_file root "build/debug/compile_commands.json"
        (database root "src/entry.S"
           (Printf.sprintf "clang -c %s/src/entry.S -o /dev/null" root));
      let result = invoke root [ "tidy"; "--compile-commands"; path ] in
      if result.status <> 0 then
        Alcotest.failf "tidy failed (is clang-tidy in the devshell?)\n%s"
          (describe result);
      check_contains "no translation units" result.stdout "no translation units");
  (* A diagnostic inside a directory the unit marks -isystem is third-party
     code: it must not fail the gate. The same header found through -I is user
     code and must fail. *)
  with_root (fun root ->
      write_file root "third_party/bad.hpp" "#error third party defect\n";
      write_file root "src/main.cpp"
        "#include <bad.hpp>\nint main() { return 0; }\n";
      write_file root ".clang-tidy" "Checks: \"-*,bugprone-*\"\n";
      let path = Filename.concat root "build/debug/compile_commands.json" in
      let command include_flag =
        Printf.sprintf "clang++ %s %s/third_party -std=c++23 -c %s/src/main.cpp"
          include_flag root root
      in
      write_file root "build/debug/compile_commands.json"
        (database root "src/main.cpp" (command "-isystem"));
      let suppressed = invoke root [ "tidy"; "--compile-commands"; path ] in
      if suppressed.status <> 0 then
        Alcotest.failf "a system-header diagnostic failed the gate\n%s"
          (describe suppressed);
      check_contains "system header passes" suppressed.stdout
        "1 database, 1 unit";
      write_file root "build/debug/compile_commands.json"
        (database root "src/main.cpp" (command "-I"));
      let enforced = invoke root [ "tidy"; "--compile-commands"; path ] in
      check_exit 1 enforced)

(* ------------------------------------------------------------------ *)
(* bootgen: --write then --check pass, a hand edit makes --check fail. *)

let check_bootgen () =
  with_root (fun root ->
      let result = invoke root [ "bootgen"; "--check" ] in
      check_exit 1 result;
      check_contains "missing outputs are stale" result.stderr
        "limine_requests.hpp");
  with_root (fun root ->
      let result = invoke root [ "bootgen"; "--write" ] in
      check_exit 0 result;
      check_contains "write reports" result.stdout "4 file(s) written";
      let clean = invoke root [ "bootgen"; "--check" ] in
      check_exit 0 clean;
      check_contains "check reports" clean.stdout "4 file(s) current";
      write_file root "dreados/kernel/gen/limine.conf"
        "/* generated by 'dread bootgen --write'; do not edit, the table owns \
         this file (dreados/kernel/gen/limine.conf) */\n\
         timeout: 5\n";
      let stale = invoke root [ "bootgen"; "--check" ] in
      check_exit 1 stale;
      check_contains "the stale file is named" stale.stderr
        "dreados/kernel/gen/limine.conf";
      let help = invoke root [ "bootgen"; "--write"; "--check" ] in
      check_exit 2 help)

let () =
  let open Alcotest in
  run
    ~argv:[| Sys.argv.(0) |]
    "integration"
    [
      ("gates", [ test_case "lifecycle" `Quick check_gates ]);
      ("budgets", [ test_case "--check" `Quick check_budgets ]);
      ("workflows", [ test_case "lint" `Quick check_workflows ]);
      ("style", [ test_case "qualified uses" `Quick check_style ]);
      ("tidy", [ test_case "compile database" `Quick check_tidy ]);
      ("bootgen", [ test_case "write and check" `Quick check_bootgen ]);
    ]
