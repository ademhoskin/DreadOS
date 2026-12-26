(* The workflow subcommands: every sequence a recipe used to run, dispatched in
   one place. Gate-shaped commands record through `gates run` exactly as the
   old recipes did, so the exit-code contract (0/1/2/78) is unchanged. Children
   run in the repository root, per [Proc]. *)

let tiers =
  [
    "harness";
    "budgets";
    "host";
    "kernel";
    "qemu";
    "shape";
    "uapi";
    "kvm";
    "dreadstd";
    "boot";
  ]

let benches = [ "shape"; "uapi"; "latency"; "uapi-bench"; "tsc" ]
let subcommands = Subs.subcommands

let unknown kind name known =
  raise
    (Error.usage (kind ^ " '" ^ name ^ "'; known: " ^ String.concat ", " known))

(* Arms that accept no arguments refuse them loudly; nothing is silently
   dropped. *)
let no_flags command rest =
  match rest with
  | [] -> ()
  | first :: _ ->
      raise
        (Error.usage
           (Printf.sprintf "./dread %s takes no arguments (unexpected '%s')"
              command first))

(* A wrapped harness command reports its exit code; a nonzero one is a gate
   failure, not a silent pass. *)
let run_command command args =
  let code = command args in
  if code <> Error.to_int Error.Pass then raise (Error.fail "the step failed")

let cmake args = Proc.run_checked ("cmake" :: args)
let bash script = Proc.run_checked [ "bash"; "-c"; script ]
let dread args = Proc.run_checked ("build/debug/dread" :: args)

let build rest =
  no_flags "build" rest;
  cmake [ "--preset"; "debug" ];
  bash "cd dreadtools && dune build @all";
  Proc.run_checked [ "bash"; "dreadtools/tools/bridge.sh"; "debug" ]

let fmt_write rest =
  no_flags "fmt" rest;
  bash "cd dreadtools && dune fmt";
  Proc.run_checked [ "bash"; "dreadtools/tools/fmt.sh"; "--write" ]

let fmt_check rest =
  no_flags "fmt-check" rest;
  Proc.run_checked [ "bash"; "dreadtools/tools/fmt.sh"; "--check" ];
  bash "cd dreadtools && dune build @fmt"

let lint_dreadtools rest =
  no_flags "lint" rest;
  bash "cd dreadtools && dune build @all @fmt";
  Proc.run_checked [ "bash"; "dreadtools/tools/lint.sh" ]

let style rest =
  no_flags "style" rest;
  run_command Style.command []

let tidy rest =
  let jobs =
    match rest with
    | [] -> []
    | [ "--jobs"; value ] -> [ "--jobs"; value ]
    | first :: _ ->
        raise
          (Error.usage
             (Printf.sprintf
                "./dread tidy accepts only --jobs <value> (unexpected '%s')"
                first))
  in
  (* Tidy resolves a relative --compile-commands against the working
     directory, so the paths are anchored at the repository root. *)
  run_command Tidy.command
    ([
       "--compile-commands";
       Filename.concat (Tree.root ()) "build/debug/compile_commands.json";
       "--compile-commands";
       Filename.concat (Tree.root ()) "build/host/compile_commands.json";
       "--compile-commands";
       Filename.concat (Tree.root ()) "dreadstd/compile_commands.json";
     ]
    @ jobs)

let gate name command = dread ([ "gates"; "run"; name; "--" ] @ command)

let budget_gate () =
  gate "budgets" [ "build/debug/dread"; "budgets"; "--check" ]

let harness_gate () =
  gate "harness"
    [
      "bash";
      "-c";
      "cd dreadtools && dune build --no-buffer --force @runtest && \
       ../build/debug/dread selftest";
    ]

let host_gate () =
  cmake [ "--preset"; "host" ];
  gate "host"
    [
      "bash";
      "-c";
      "cmake --build --preset host && ctest --preset host --output-on-failure";
    ]

let kernel_gate () =
  cmake [ "--preset"; "debug" ];
  Proc.run_checked [ "bash"; "dreados/tools/link-smoke.sh" ];
  gate "kernel"
    [
      "bash";
      "-c";
      "cmake --build --preset debug --target vmlinux && bash \
       dreados/tools/artifacts.sh build/debug/vmlinux";
    ]

(* The dreadstd database step mirrors the vendored justfile's `cc`: configure
   dreadstd/build (with the compiler-drift guard) and symlink the database
   where clang-tidy looks. Building bench_tsc also generates
   thresholds_embed.inc, which tsc_bench.cpp includes and tidy would otherwise
   report as a missing file. *)
let dreadstd_database () =
  bash "cd dreadstd && just cc";
  bash "cd dreadstd && cmake --build --preset dev --target bench_tsc"

let check rest =
  no_flags "check" rest;
  fmt_check [];
  style [];
  cmake [ "--preset"; "debug" ];
  cmake [ "--preset"; "host" ];
  dreadstd_database ();
  tidy [];
  budget_gate ();
  harness_gate ();
  host_gate ();
  kernel_gate ();
  lint_dreadtools [];
  run_command Workflows.command [];
  run_command Bootgen.command [ "--check" ];
  run_command Umbrella.command [ "--check" ]

let shape_gate () =
  cmake [ "--preset"; "shape" ];
  gate "shape" [ "build/debug/dread"; "bench"; "--gate"; "shape" ]

let uapi_gate () =
  cmake [ "--preset"; "shape" ];
  gate "uapi" [ "build/debug/dread"; "bench"; "--gate"; "uapi" ]

let kvm_gate bench_gate =
  cmake [ "--preset"; "release" ];
  gate "kvm" [ "build/debug/dread"; "bench"; "--gate"; bench_gate ]

let qemu_gate () =
  cmake [ "--preset"; "release" ];
  gate "qemu" [ "bash"; "dreadtools/tools/boot-matrix.sh" ]

let dreadstd_gate () =
  gate "dreadstd" [ "bash"; "-c"; "cd dreadstd && just check" ]

let check_full rest =
  no_flags "check-full" rest;
  check [];
  qemu_gate ();
  shape_gate ();
  uapi_gate ()

let check_strict rest =
  no_flags "check-strict" rest;
  check_full [];
  run_command Gates.command [ "status"; "--strict" ]

let iso_steps () =
  cmake [ "--preset"; "release" ];
  cmake [ "--build"; "--preset"; "release"; "--target"; "vmlinux" ];
  Proc.run_checked
    [
      "bash";
      "dreados/tools/mkiso.sh";
      "--kernel";
      "build/release/vmlinux";
      "--out";
      "build/dread.iso";
    ]

let iso rest =
  no_flags "iso" rest;
  iso_steps ()

(* test <tier>: one gate tier, default host. *)
let test_tier name =
  match name with
  | "harness" -> harness_gate ()
  | "budgets" -> budget_gate ()
  | "host" -> host_gate ()
  | "kernel" -> kernel_gate ()
  | "qemu" -> qemu_gate ()
  | "shape" -> shape_gate ()
  | "uapi" -> uapi_gate ()
  | "kvm" -> kvm_gate "latency"
  | "dreadstd" -> dreadstd_gate ()
  | "boot" ->
      ignore (iso []);
      gate "qemu"
        [
          "build/debug/dread";
          "qemu";
          "--iso";
          "build/dread.iso";
          "--expect";
          "dread: boot ok";
          "--expect";
          "dread: memmap ok";
          "--expect";
          "dread: mm init ok";
          "--expect";
          "dread: test smoke ok";
          "--exit-code";
          "0";
        ]
  | _ -> unknown "tier" name tiers

let bench name =
  match name with
  | "shape" -> shape_gate ()
  | "uapi" -> uapi_gate ()
  | "latency" -> kvm_gate "latency"
  | "uapi-bench" -> kvm_gate "uapi-bench"
  | "tsc" -> bash "cd dreadstd && just bench-tsc"
  | _ -> unknown "bench" name benches

let gen rest =
  match rest with
  | [] -> run_command Bootgen.command [ "--write" ]
  | [ "--write" ] -> run_command Bootgen.command [ "--write" ]
  | [ "--check" ] -> run_command Bootgen.command [ "--check" ]
  | _ -> raise (Error.usage "usage: ./dread gen [--write|--check]")

let run rest =
  no_flags "run" rest;
  build [];
  iso [];
  dread [ "qemu"; "--iso"; "build/dread.iso"; "--interactive" ]

let clean rest =
  no_flags "clean" rest;
  Proc.run_checked [ "rm"; "-rf"; "build" ]

let status rest = run_command Gates.command ("status" :: rest)

let mutate config =
  Proc.run_checked [ "bash"; "dreadtools/tools/mutate.sh"; config ]

let usage_text =
  {|./dread <subcommand>

check        the commit gate: fmt-check, style, tidy, budgets, harness, host,
             kernel, lint, lint-workflows, gen --check
check-full   check plus the qemu, shape and uapi tiers
check-strict check-full, then every tier must have proved its claim
test <tier>  one gate tier, default host: harness budgets host kernel qemu
             shape uapi kvm dreadstd boot
bench <name> shape uapi latency uapi-bench tsc
fmt          dune fmt + fmt.sh --write
fmt-check    fmt.sh --check + dune build @fmt
lint         dreadtools @all @fmt + lint.sh
lint-workflows
style
tidy
gen          bootgen --write; `./dread gen --check` is bootgen --check
iso          release vmlinux + mkiso
run          build + iso + qemu --interactive
build        cmake --preset debug, dune build @all, bridge
clean        rm -rf build
status       the gate table
status-md    the gate table as Markdown
mutate [config]  mutation lane, default mull.yaml
mutate-full      mutation lane, mull-full.yaml

Run inside the devshell: ./dread builds the harness on first use.|}

let dispatch argv =
  match argv with
  | [] -> print_endline usage_text
  | command :: rest -> (
      match command with
      | "check" -> check rest
      | "check-full" -> check_full rest
      | "check-strict" -> check_strict rest
      | "test" -> (
          match rest with
          | [] -> test_tier "host"
          | [ tier ] -> test_tier tier
          | _ -> raise (Error.usage "usage: ./dread test [<tier>]"))
      | "bench" -> (
          match rest with
          (* The harness-side form, `bench --gate <g> ...`, is Bench's; the
             workflow form is `bench <name>`. *)
          | [] -> ignore (Bench.command rest)
          | "--gate" :: _ -> ignore (Bench.command rest)
          | [ name ] -> bench name
          | _ -> raise (Error.usage "usage: ./dread bench <name>"))
      | "fmt" -> fmt_write rest
      | "fmt-check" -> fmt_check rest
      | "lint" -> lint_dreadtools rest
      | "lint-workflows" ->
          no_flags "lint-workflows" rest;
          run_command Workflows.command []
      | "style" -> style rest
      | "tidy" -> tidy rest
      | "gen" -> gen rest
      | "iso" -> iso rest
      | "run" -> run rest
      | "build" -> build rest
      | "clean" -> clean rest
      | "status" -> status rest
      | "status-md" ->
          no_flags "status-md" rest;
          run_command Gates.command [ "status"; "--markdown" ]
      | "mutate" -> (
          match rest with
          | [] -> mutate "mull.yaml"
          | [ config ] -> mutate config
          | _ -> raise (Error.usage "usage: ./dread mutate [<config>]"))
      | "mutate-full" ->
          no_flags "mutate-full" rest;
          mutate "mull-full.yaml"
      | "help" | "--help" | "-h" -> print_endline usage_text
      | other -> unknown "subcommand" other subcommands)

let command argv =
  dispatch argv;
  match argv with
  | [] -> Error.to_int Error.Usage
  | _ -> Error.to_int Error.Pass
