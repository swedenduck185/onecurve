# onecurve.ko for one kernel. Call through kernelPackages.callPackage so that
# `kernel` and `kernelModuleMakeFlags` belong to the same kernel.
{ lib, stdenv, kernel, kernelModuleMakeFlags ? [ ], src }:

stdenv.mkDerivation {
  pname = "onecurve";
  version = "1.0.0-${kernel.version}";
  inherit src;

  nativeBuildInputs = kernel.moduleBuildDependencies;
  hardeningDisable = [ "pic" "format" ];

  buildPhase = ''
    runHook preBuild
    make -C ${kernel.dev}/lib/modules/${kernel.modDirVersion}/build \
      M=$PWD/linux ${lib.escapeShellArgs kernelModuleMakeFlags} modules
    runHook postBuild
  '';

  installPhase = ''
    runHook preInstall
    install -Dm444 linux/onecurve.ko \
      $out/lib/modules/${kernel.modDirVersion}/kernel/drivers/input/misc/onecurve.ko
    runHook postInstall
  '';

  meta = {
    description = "Mouse curve kernel module with Windows Raw Accel-identical arithmetic";
    license = lib.licenses.gpl2Plus;
    platforms = [ "x86_64-linux" "aarch64-linux" ];
  };
}
