# mull 0.39.1 from the upstream release debs, pinned to LLVM 22.
#
# nixpkgs does not package mull, and mull's compiler plugin is version-locked to
# the clang that loads it. The pinned nixpkgs carries llvmPackages_22 at 22.1.8,
# which is exactly the LLVM the upstream `Mull-22-...-LLVM-22.1.8` plugin was
# built against, so the prebuilt artefacts are used as-is and only their
# RUNPATH is rewritten to the nix store.
#
# mull-runner and mull-reporter are version-agnostic since 0.36, so they come
# from the generic release deb of the same version. No source build is needed.
{
  lib,
  stdenv,
  fetchurl,
  dpkg,
  autoPatchelfHook,
  makeWrapper,
  llvmPackages_22,
}:

let
  # Generic tools: mull-runner, mull-reporter.
  core = fetchurl {
    url = "https://github.com/mull-project/mull/releases/download/0.39.1/Mull-0.39.1-debian-amd64-13.deb";
    hash = "sha256-FUsW9Zooq/y35Li4hU+5NZObmjWkFnKlJYUoqWpuawM=";
  };

  # LLVM 22 plugin, built against LLVM 22.1.8.
  plugin = fetchurl {
    url = "https://github.com/mull-project/mull/releases/download/0.39.1/Mull-22-0.39.1-LLVM-22.1.8-debian-amd64-13.deb";
    hash = "sha256-Sm0BIUbXoLMIYHSaTI2r1aormLBf9d3sbxxJL4o+jFw=";
  };
in
stdenv.mkDerivation {
  pname = "mull";
  version = "0.39.1";

  srcs = [
    core
    plugin
  ];

  nativeBuildInputs = [
    dpkg
    autoPatchelfHook
    makeWrapper
  ];

  buildInputs = [
    llvmPackages_22.libllvm
    llvmPackages_22.libclang
    stdenv.cc.cc.lib
  ];

  dontConfigure = true;
  dontBuild = true;

  unpackPhase = ''
    runHook preUnpack
    mkdir -p core plugin
    dpkg-deb --fsys-tarfile ${core} | tar -x -C core
    dpkg-deb --fsys-tarfile ${plugin} | tar -x -C plugin
    runHook postUnpack
  '';

  installPhase = ''
    runHook preInstall
    install -Dm755 core/usr/bin/mull-runner $out/bin/mull-runner
    install -Dm755 core/usr/bin/mull-reporter $out/bin/mull-reporter
    install -Dm755 plugin/usr/lib/mull-ir-frontend-22 $out/lib/mull-ir-frontend-22
    runHook postInstall
  '';

  # Keep the plugin path with the package: the compile flag needs it and the
  # shell exports it, so no caller has to know the store layout.
  postFixup = ''
    wrapProgram $out/bin/mull-runner --set-default MULL_IR_FRONTEND $out/lib/mull-ir-frontend-22
    wrapProgram $out/bin/mull-reporter --set-default MULL_IR_FRONTEND $out/lib/mull-ir-frontend-22
  '';

  meta = {
    description = "Practical mutation testing and fault injection for C and C++ (LLVM 22)";
    homepage = "https://mull-project.com";
    license = lib.licenses.asl20;
    platforms = [ "x86_64-linux" ];
    sourceProvenance = [ lib.sourceTypes.binaryNativeCode ];
  };
}
