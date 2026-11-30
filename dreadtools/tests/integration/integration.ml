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

let check_status_markdown () =
  with_root (fun root ->
      gates_root root;
      let result = invoke root [ "status"; "--markdown" ] in
      check_exit 0 result;
      match String.split_on_char '\n' result.stdout with
      | first :: _ ->
          if not (String.starts_with ~prefix:"| tier |" first) then
            Alcotest.failf "markdown table does not start with the header: %S"
              first
      | [] -> Alcotest.failf "status --markdown printed nothing")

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
(* workflows: run steps call ./dread subcommands, jobs need the keys
   the linter requires, and a tree with no workflows is a missing tier. *)

let workflow ~timeout ~recipe =
  String.concat "\n"
    ([ "jobs:"; "  build:"; "    runs-on: ubuntu-latest" ]
    @ (if timeout then [ "    timeout-minutes: 5" ] else [])
    @ [ "    steps:"; "      - run: " ^ recipe; "" ])

let workflow_root root ~timeout ~recipe =
  write_file root "dread" "#!/usr/bin/env bash\n";
  write_file root ".forgejo/workflows/ci.yml" (workflow ~timeout ~recipe)

let check_workflows () =
  with_root (fun root ->
      workflow_root root ~timeout:true ~recipe:"./dread check";
      let result = invoke root [ "workflows" ] in
      check_exit 0 result;
      check_contains "workflows pass" result.stdout "PASS  workflows: 1 file(s)");
  with_root (fun root ->
      workflow_root root ~timeout:true ~recipe:"./dread dropped";
      let result = invoke root [ "workflows" ] in
      check_exit 1 result;
      check_contains "unknown subcommand" result.stderr "dropped");
  with_root (fun root ->
      workflow_root root ~timeout:true ~recipe:"./dread check-full";
      let result = invoke root [ "workflows" ] in
      check_exit 0 result);
  with_root (fun root ->
      workflow_root root ~timeout:false ~recipe:"./dread check";
      let result = invoke root [ "workflows" ] in
      check_exit 1 result;
      check_contains "missing timeout" result.stderr "timeout-minutes");
  with_root (fun root ->
      write_file root "dread" "#!/usr/bin/env bash\n";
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
      write_file root "build/debug/compile_commands.json"
        (database root "src/good.cpp"
           (Printf.sprintf "clang++ -std=c++23 -c %s/src/good.cpp -o /dev/null"
              root));
      let result = invoke root [ "tidy" ] in
      if result.status <> 0 then
        Alcotest.failf "tidy failed (is clang-tidy in the devshell?)\n%s"
          (describe result);
      check_contains "tidy pass" result.stdout "1 database, 1 unit");
  (* Two databases: the fixed debug and host paths are both linted, and the
     file both databases name is linted once. *)
  with_root (fun root ->
      write_file root "src/shared.cpp" "int main() { return 0; }\n";
      write_file root "src/host_only.cpp" "int host_only() { return 0; }\n";
      write_file root ".clang-tidy" "Checks: \"-*,bugprone-*\"\n";
      write_file root "build/debug/compile_commands.json"
        (database_of root "build/debug" [ "src/shared.cpp" ]);
      write_file root "build/host/compile_commands.json"
        (database_of root "build/host"
           [ "src/shared.cpp"; "src/host_only.cpp" ]);
      let result = invoke root [ "tidy" ] in
      if result.status <> 0 then
        Alcotest.failf "tidy failed (is clang-tidy in the devshell?)\n%s"
          (describe result);
      check_contains "the union is deduplicated" result.stdout
        "2 databases, 2 units");
  (* One database absent: the present one is still linted. *)
  with_root (fun root ->
      write_file root "src/good.cpp" "int main() { return 0; }\n";
      write_file root ".clang-tidy" "Checks: \"-*,bugprone-*\"\n";
      write_file root "build/debug/compile_commands.json"
        (database_of root "build/debug" [ "src/good.cpp" ]);
      let result = invoke root [ "tidy" ] in
      if result.status <> 0 then
        Alcotest.failf "tidy failed (is clang-tidy in the devshell?)\n%s"
          (describe result);
      check_contains "the present database is linted" result.stdout
        "1 database, 1 unit");
  (* Every database absent: SKIP, exit 0. *)
  with_root (fun root ->
      let result = invoke root [ "tidy" ] in
      check_exit 0 result;
      check_contains "all absent skips" result.stdout "no compile database");
  with_root (fun root ->
      write_file root "src/entry.S" "nop\n";
      write_file root "build/debug/compile_commands.json"
        (database root "src/entry.S"
           (Printf.sprintf "clang -c %s/src/entry.S -o /dev/null" root));
      let result = invoke root [ "tidy" ] in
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
      let command include_flag =
        Printf.sprintf "clang++ %s %s/third_party -std=c++23 -c %s/src/main.cpp"
          include_flag root root
      in
      write_file root "build/debug/compile_commands.json"
        (database root "src/main.cpp" (command "-isystem"));
      let suppressed = invoke root [ "tidy" ] in
      if suppressed.status <> 0 then
        Alcotest.failf "a system-header diagnostic failed the gate\n%s"
          (describe suppressed);
      check_contains "system header passes" suppressed.stdout
        "1 database, 1 unit";
      write_file root "build/debug/compile_commands.json"
        (database root "src/main.cpp" (command "-I"));
      let enforced = invoke root [ "tidy" ] in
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

(* ------------------------------------------------------------------ *)
(* flow: subcommand argument validation and the help/usage contract, without
   running any gate (unknown names exit 2 before anything is spawned). *)

let check_flow () =
  with_root (fun root ->
      write_file root "dread" "#!/usr/bin/env bash\n";
      let result = invoke root [ "test"; "nope" ] in
      check_exit 2 result;
      check_contains "unknown tier names the known set" result.stderr
        "known: harness, budgets, host, kernel, qemu, shape, uapi, kvm, \
         dreadstd, boot";
      let bench = invoke root [ "bench"; "nope" ] in
      check_exit 2 bench;
      check_contains "unknown bench names the known set" bench.stderr
        "known: shape, uapi, latency, uapi-bench, tsc";
      let missing = invoke root [ "bench" ] in
      check_exit 2 missing;
      check_contains "bench without a name is usage" missing.stderr
        "--gate is required";
      let extra = invoke root [ "test"; "host"; "extra" ] in
      check_exit 2 extra;
      check_contains "test with an extra argument is usage" extra.stderr
        "usage: ./dread test [<tier>]";
      let build_extra = invoke root [ "build"; "extra" ] in
      check_exit 2 build_extra;
      check_contains "build with an argument is usage" build_extra.stderr
        "./dread build takes no arguments (unexpected 'extra')";
      let tidy_bogus = invoke root [ "tidy"; "--bogus" ] in
      check_exit 2 tidy_bogus;
      check_contains "tidy with an unknown flag is usage" tidy_bogus.stderr
        "./dread tidy accepts only --jobs <value> (unexpected '--bogus')";
      let gen_bogus = invoke root [ "gen"; "--bogus" ] in
      check_exit 2 gen_bogus;
      check_contains "gen with an unknown flag is usage" gen_bogus.stderr
        "usage: ./dread gen [--write|--check]";
      let unknown = invoke root [ "frobnicate" ] in
      check_exit 2 unknown;
      check_contains "an unknown subcommand is usage" unknown.stderr
        "unknown command 'frobnicate'";
      let help = invoke root [ "--help" ] in
      check_exit 0 help;
      check_contains "help lists the workflow group first" help.stdout
        "workflow subcommands (the ./dread entry point)";
      check_contains "help lists the commit gate" help.stdout
        "check        the commit gate";
      check_contains "help keeps the harness group" help.stdout
        "harness-side commands (used by CI and the workflow subcommands)";
      let noargs = invoke root [] in
      check_exit 2 noargs;
      check_contains "no arguments print usage" noargs.stderr
        "dread <command> [flags]")

let () =
  let open Alcotest in
  run
    ~argv:[| Sys.argv.(0) |]
    "integration"
    [
      ("gates", [ test_case "lifecycle" `Quick check_gates ]);
      ("status", [ test_case "markdown header" `Quick check_status_markdown ]);
      ("budgets", [ test_case "--check" `Quick check_budgets ]);
      ("workflows", [ test_case "lint" `Quick check_workflows ]);
      ("flow", [ test_case "argument validation" `Quick check_flow ]);
      ("style", [ test_case "qualified uses" `Quick check_style ]);
      ("tidy", [ test_case "compile database" `Quick check_tidy ]);
      ("bootgen", [ test_case "write and check" `Quick check_bootgen ]);
    ]
