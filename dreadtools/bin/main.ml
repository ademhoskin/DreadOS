let usage =
  {|dread <command> [flags]

workflow subcommands (the ./dread entry point):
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

harness-side commands (used by CI and the workflow subcommands):
gates      status [--markdown] [--strict]
gates      require <tier>
gates      run <tier> [--strict] -- <command...>
budgets    [--check]
workflows
tidy       [--compile-commands <path>] [--jobs N]
tidy-umbrella [--write|--check]
bootgen    [--write|--check]
style
qemu       --iso <path> [--expect <marker>]... [--forbid <marker>]... [--exit-code N|--any-exit]
           [--serial <path>] [--smp N] [--mem <size>] [--icount] [--kvm] [--trace]
           [--interactive] [--timeout S] [--extra <arg>]...
bench      --gate shape|uapi|latency|uapi-bench [--iso <path>] [--serial <path>]
           [--timeout S]
netsock    inject|collect <flags>
selftest
version
help|}

(* Approved change from the C++ binary: the compiler line names the OCaml
   toolchain that built this binary instead of clang. *)
let version () =
  print_endline "dread 0.1.0";
  Printf.printf "ocaml %s\n" Sys.ocaml_version;
  Error.to_int Error.Pass

let report_failure message = Printf.eprintf "dread: %s\n" message

let rec dispatch argv =
  match argv with
  | [] ->
      prerr_endline usage;
      Error.to_int Error.Usage
  | command :: rest ->
      if command = "version" then version ()
      else if command = "help" || command = "--help" || command = "-h" then begin
        print_endline usage;
        Error.to_int Error.Pass
      end
      else if List.mem command Flow.subcommands then Flow.command argv
      else if command = "qemu" then Qemu.command rest
      else if command = "bench" then Bench.command rest
      else if command = "netsock" then Netsock.command rest
      else if command = "gates" then Gates.command rest
      else if command = "budgets" then Budgets.command rest
      else if command = "workflows" then Workflows.command rest
      else if command = "tidy" then Tidy.command rest
      else if command = "tidy-umbrella" then Umbrella.command rest
      else if command = "style" then Style.command rest
      else if command = "bootgen" then Bootgen.command rest
      else if command = "selftest" then Selftest.run dispatch rest
      else begin
        Printf.eprintf "dread: unknown command '%s'\n\n%s\n" command usage;
        Error.to_int Error.Usage
      end

let run () =
  let argv = match Array.to_list Sys.argv with [] -> [] | _ :: rest -> rest in
  try dispatch argv with
  | Error.Tool_error (code, message) ->
      report_failure message;
      Error.to_int code
  | exn ->
      report_failure ("internal error: " ^ Printexc.to_string exn);
      Error.to_int Error.Usage
