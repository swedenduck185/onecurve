# NixOS module:
#   imports = [ onecurve.nixosModules.default ];
#   services.onecurve = { enable = true; profile = ./my-curve.ocp; };
self:
{ config, lib, pkgs, ... }:

let
  cfg = config.services.onecurve;
  cli = pkgs.callPackage ./cli.nix { src = self; };
  kmod = config.boot.kernelPackages.callPackage ./kmod.nix { src = self; };
in
{
  options.services.onecurve = {
    enable = lib.mkEnableOption "OneCurve mouse curve (Raw Accel-identical arithmetic)";
    profile = lib.mkOption {
      type = lib.types.nullOr lib.types.path;
      default = null;
      description = "OneCurve profile (.ocp) to load at boot. The same file applies on Windows.";
    };
  };

  config = lib.mkIf cfg.enable {
    boot.extraModulePackages = [ kmod ];
    boot.kernelModules = [ "onecurve" ];
    # Two curve modules would stack their acceleration.
    boot.blacklistedKernelModules = [ "yeetmouse" "leetmouse" ];
    environment.systemPackages = [ cli ];
    environment.pathsToLink = [ "/share/onecurve" ];

    systemd.services.onecurve = lib.mkIf (cfg.profile != null) {
      description = "Load the OneCurve mouse curve";
      wantedBy = [ "multi-user.target" ];
      after = [ "systemd-modules-load.service" ];
      wants = [ "systemd-modules-load.service" ];
      serviceConfig = {
        Type = "oneshot";
        RemainAfterExit = true;
        # "-": boot.kernelModules already loads it; before the first reboot
        # modprobe looks in the booted generation and cannot find it.
        ExecStartPre = "-${pkgs.kmod}/bin/modprobe onecurve";
        ExecStart = "${cli}/bin/onecurve apply ${cfg.profile}";
      };
      restartTriggers = [ cfg.profile ];
    };

    # If the module is reloaded by hand, put the curve back.
    services.udev.extraRules = lib.mkIf (cfg.profile != null) ''
      ACTION=="add", SUBSYSTEM=="misc", KERNEL=="onecurve", RUN+="${pkgs.systemd}/bin/systemctl --no-block restart onecurve.service"
    '';
  };
}
