let usage =
  {|dread <command> [flags]

gates      status [--markdown] [--strict]
gates      require <tier>
gates      run <tier> [--strict] -- <command...>
budgets    [--check]
workflows
tidy       [--compile-commands <path>] [--jobs N]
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
      else if command = "qemu" then Qemu.command rest
      else if command = "bench" then Bench.command rest
      else if command = "netsock" then Netsock.command rest
      else if command = "gates" then Gates.command rest
      else if command = "budgets" then Budgets.command rest
      else if command = "workflows" then Workflows.command rest
      else if command = "tidy" then Tidy.command rest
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
