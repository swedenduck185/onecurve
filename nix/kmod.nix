# onecurve.ko for one kernel. Call through kernelPackages.callPackage so that
# `kernel` and `kernelModuleMakeFlags` belong to the same kernel.
{ lib, stdenv, kernel, kernelModuleMakeFlags ? [ ], src }:

stdenv.mkDerivation {
  pname = "onecurve";
  version = "1.1.0-${kernel.version}";
  inherit src;

  nativeBuildInputs = kernel.moduleBuildDependencies;
  hardeningDisable = [ "pic" "format" ];

  buildPhase = ''
    runHook preBuild
    make -C ${kernel.dev}/lib/modules/${kernel.modDirVersion}/build \
      M=$PWD/linux ${lib.escapeShellArgs kernelModuleMakeFlags} modules
    runHook postBuild
  '';

  # modules_install runs the kernel's signing/digest step (kernelModuleMakeFlags
  # sets cmd_sign on NixOS) and compresses, like any other external module.
  installPhase = ''
    runHook preInstall
    make -C ${kernel.dev}/lib/modules/${kernel.modDirVersion}/build \
      M=$PWD/linux ${lib.escapeShellArgs kernelModuleMakeFlags} \
      INSTALL_MOD_PATH=$out modules_install
    runHook postInstall
  '';

  meta = {
    description = "Mouse curve kernel module with Windows Raw Accel-identical arithmetic";
    license = lib.licenses.gpl2Plus;
    platforms = [ "x86_64-linux" "aarch64-linux" ];
  };
}
