(* The accepted ./dread subcommand names. One list, so dispatch and the
   workflows linter agree without depending on each other. *)

let subcommands =
  [
    "check";
    "check-full";
    "check-strict";
    "test";
    "bench";
    "fmt";
    "fmt-check";
    "lint";
    "lint-workflows";
    "style";
    "tidy";
    "gen";
    "iso";
    "run";
    "build";
    "clean";
    "status";
    "status-md";
    "mutate";
    "mutate-full";
  ]

let harness_commands =
  [
    "gates";
    "budgets";
    "workflows";
    "tidy";
    "tidy-umbrella";
    "bootgen";
    "style";
    "qemu";
    "bench";
    "netsock";
    "selftest";
    "version";
    "help";
    "status";
    "status-md";
  ]
