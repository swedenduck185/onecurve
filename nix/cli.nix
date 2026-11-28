{ lib, stdenv, src }:

stdenv.mkDerivation {
  pname = "onecurve-cli";
  version = "1.0.0";
  inherit src;

  buildPhase = ''
    runHook preBuild
    $CC -O2 -ffp-contract=off -Icore -c core/oc_core.c -o oc_core.o
    $CC -O2 -Icore -c core/oc_soft.c -o oc_soft.o
    $CXX -O2 -std=c++20 -ffp-contract=off -Wno-changes-meaning \
      -Icore -Icli -Ithird_party/rawaccel-common \
      cli/main.cpp oc_core.o oc_soft.o -o onecurve
    runHook postBuild
  '';

  installPhase = ''
    runHook preInstall
    install -Dm755 onecurve $out/bin/onecurve
    install -Dm644 -t $out/share/onecurve/profiles profiles/*.ocp
    install -Dm644 -t $out/share/onecurve editor/onecurve-editor.html README.md docs/VERIFICATION.md
    runHook postInstall
  '';

  meta = {
    description = "Apply one mouse curve with identical arithmetic on Windows (Raw Accel) and Linux";
    license = lib.licenses.gpl2Plus;
    mainProgram = "onecurve";
  };
}
