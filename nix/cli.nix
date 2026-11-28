{ lib, stdenv, src, runTests ? false }:

stdenv.mkDerivation {
  pname = "onecurve-cli";
  version = "1.1.0";
  inherit src;

  makeFlags = [ "CC=${stdenv.cc.targetPrefix}cc" "CXX=${stdenv.cc.targetPrefix}c++" ];
  buildFlags = [ "build/onecurve" ];

  doCheck = runTests;
  checkTarget = "test";
  preCheck = "patchShebangs tests";

  installPhase = ''
    runHook preInstall
    install -Dm755 build/onecurve $out/bin/onecurve
    install -Dm644 -t $out/share/onecurve/profiles profiles/*.ocp
    install -Dm644 -t $out/share/onecurve editor/onecurve-editor.html README.md docs/VERIFICATION.md docs/IMPORTING.md
    runHook postInstall
  '';

  meta = {
    description = "One mouse curve, bit-identical on Windows (Raw Accel) and Linux; imports Raw Accel, YeetMouse, maccel, Custom Curve and more";
    license = lib.licenses.gpl2Plus;
    mainProgram = "onecurve";
    platforms = [ "x86_64-linux" ];
  };
}
