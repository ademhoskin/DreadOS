{
  # dreadstd development shell.
  #
  # The compiler is pinned, not inherited: clang 23.1.3 comes from
  # llvmPackages_23, the same source as clang-format, clang-tidy and clangd. The
  # host's own compiler is irrelevant inside the shell, so the build, the
  # formatter, the linter and the editor cannot end up on different versions.
  #
  # One compiler, no floor: the library targets clang, so the shell carries the
  # pinned one and no gate reaches for a second toolchain.
  #
  # mkShellNoCC, not mkShell: the latter prepends nixpkgs' gcc wrapper to PATH
  # ahead of every explicitly listed tool, which would silently win over the
  # clang above on the `cc` name.
  description = "dreadstd development shell: clang 23 and every tool the gate runs, pinned";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = {
    self,
    nixpkgs,
  }: let
    systems = ["x86_64-linux" "aarch64-linux"];
    each = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
  in {
    devShells = each (pkgs: let
      # nixpkgs builds doxygen WITHOUT libclang, and a doxygen without libclang
      # silently ignores CLANG_ASSISTED_PARSING: the devshell would then parse
      # the headers with doxygen's own scanner while the docs were written
      # against a clang-assisted one. Two builds, two answers, no warning.
      #
      # `use_libclang=ON` needs LLVM's CMake package config, not just the
      # shared library, hence the three inputs.
      doxygenWithClang = pkgs.doxygen.overrideAttrs (old: {
        cmakeFlags = (old.cmakeFlags or []) ++ ["-Duse_libclang=ON"];
        buildInputs =
          (old.buildInputs or [])
          ++ [
            pkgs.llvmPackages.llvm
            pkgs.llvmPackages.libclang
            pkgs.llvmPackages.clang-unwrapped
          ];
      });
    in {
      default = pkgs.mkShellNoCC {
        packages = with pkgs; [
          llvmPackages_23.clang
          llvmPackages_23.clang-tools
          cmake
          ninja
          just
          doxygenWithClang
          graphviz
          cmake-format
          alejandra
          # `xxd -i` embeds committed fixture data; the bench does not read
          # bench/thresholds.txt at runtime, so a missing file is a build error
          # and never a silently skipped bound.
          xxd
          # Lean 4, core only: the proofs in verification/ are bitvector and
          # integer facts, which bv_decide and decide handle without Mathlib.
          # No lake, no dependencies -- a proof is a .lean file compiled by
          # `just check-proof`.
          lean4
        ];

        shellHook = ''
          # CMake reads these on the first configure; without them it picks
          # `cc`, if one exists, instead of the pinned clang.
          export CC=clang
          export CXX=clang++

          # clang-tidy is not the compiler wrapper: it never sees the libstdc++
          # search path the wrapper injects, so <cstdio> is "not found". Export
          # the compiler's own list for every clang tool in this shell.
          export CPLUS_INCLUDE_PATH="$(
            clang++ -E -x c++ -v /dev/null 2>&1 |
              sed -n '/^#include <...> search starts here:/,/^End of search list./p' |
              sed '1d;$d;s/^ *//' | paste -sd: -
          )"

          # The measurement gates compile with a clang that adds no flags of
          # its own. The nix cc-wrapper appends -fzero-call-used-regs=used-gpr
          # after every flag a caller passes, and that spills a return value in
          # every function: the same probe reports an 8-byte frame here and 0
          # with a plain clang. A stack or instruction table taken through the
          # wrapper would describe the wrapper. `just` reads this variable;
          # outside a devshell it falls back to the plain clang++ on PATH.
          export DREADSTD_PROBE_CXX="${pkgs.llvmPackages_23.clang-unwrapped}/bin/clang++"

          # Fail rather than warn. The shell is where the toolchain comes from,
          # so a shell that cannot offer the pinned one is broken, and a warning
          # would let a build proceed on the wrong compiler.
          want=23
          for tool in clang++ clang-format clang-tidy; do
            have=$("$tool" --version 2>/dev/null | grep -oE '[0-9]+\.[0-9]+\.[0-9]+' | head -1)
            have=''${have%%.*}
            if [ "$have" != "$want" ]; then
              echo "dreadstd: $tool is ''${have:-missing}, the pinned toolchain is $want" >&2
              return 1 2>/dev/null || exit 1
            fi
          done
        '';
      };
    });

    # `nix fmt` formats this file.
    formatter = each (pkgs: pkgs.alejandra);
  };
}
