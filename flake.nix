{
  description = "DreadheadOS monorepo: toolchain, gates and QEMU harness";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
  };

  outputs =
    { self, nixpkgs }:
    let
      systems = [ "x86_64-linux" ];
      eachSystem = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
    in
    {
      devShells = eachSystem (
        pkgs:
        let
          # No opam: the libraries come from nixpkgs. The default
          # `ocamlPackages` set tracks 5.5.x, so pin 5.4.1 explicitly.
          ocaml = pkgs.ocaml-ng.ocamlPackages_5_4;
          ocaml-site-lib = "lib/ocaml/${ocaml.ocaml.version}/site-lib";
        in
        {
          default = pkgs.mkShell {
            # The kernel is freestanding and provides its own global stack canary;
            # the nix cc-wrapper hardening flags would fight both.
            hardeningDisable = [ "all" ];

            packages = with pkgs; [
              llvmPackages_23.clang
              llvmPackages_23.clang-tools
              llvmPackages_23.lld
              llvmPackages_23.llvm
              cmake
              ninja
              just
              pkg-config
              qemu
              xorriso
              git
              shellcheck
              shfmt
              nixfmt
              # `dreadstd` embeds its bench threshold table with `xxd -i` at build time.
              xxd
              # The `dread` CI harness is OCaml 5.4.1, built with dune. No opam:
              # every library comes from the pinned ocamlPackages set.
              ocaml.ocaml
              ocaml.dune_3
              ocaml.ocamlformat
              ocaml.findlib
              ocaml.yaml
              ocaml.yojson
              ocaml.alcotest
            ];

            shellHook = ''
              # nixpkgs keeps an OCaml library's cmi/dune-package files in the
              # package's `dev` output, which a plain package list does not put
              # on OCAMLPATH. Point findlib/dune at them so the shell sees the
              # same libraries without opam.
              export OCAMLPATH="${
                pkgs.lib.makeSearchPath ocaml-site-lib [
                  ocaml.yaml.dev
                  ocaml.yojson.dev
                  ocaml.alcotest.dev
                ]
              }''${OCAMLPATH:+:$OCAMLPATH}"
              # The Nix compiler wrapper injects the standard library into
              # clang++ at invocation time, so the paths are absent from the
              # compile database and clangd started here cannot find <span>.
              # Export the same search list for every clang tool in this shell.
              export CPLUS_INCLUDE_PATH="$(
                clang++ -E -x c++ -v /dev/null 2>&1 |
                  sed -n '/^#include <...> search starts here:/,/^End of search list./p' |
                  sed '1d;$d;s/^ *//' | paste -sd: -
              )"
              echo "dread: $(clang --version | head -n1)"
            '';
          };
        }
      );
    };
}
