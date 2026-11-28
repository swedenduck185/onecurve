# Boots a VM on a given kernel, loads onecurve.ko, pushes synthetic mouse
# reports through it and checks the output against `onecurve sim`.
#   nix build -L .#checks.x86_64-linux.vm-6_1   (and vm-6_6, vm-6_12, vm-latest)
{ pkgs, self, kernelPackages }:

let
  cli = pkgs.callPackage ../../nix/cli.nix { src = self; };
  probe = pkgs.runCommandCC "uinput-probe" { } ''
    mkdir -p $out/bin
    $CC -O2 ${./uinput_probe.c} -o $out/bin/uinput-probe
  '';
  profile = ../../profiles/ccp-exact.ocp;
in
pkgs.testers.runNixOSTest {
  name = "onecurve-${kernelPackages.kernel.version}";
  nodes.machine = { config, ... }: {
    boot.kernelPackages = kernelPackages;
    boot.extraModulePackages = [ (config.boot.kernelPackages.callPackage ../../nix/kmod.nix { src = self; }) ];
    environment.systemPackages = [ cli probe ];
  };
  testScript = ''
    machine.wait_for_unit("multi-user.target")
    machine.succeed("modprobe onecurve")
    print(machine.succeed("uname -r; onecurve apply ${profile}"))
    cases = [(40, 0, 50), (-40, 0, 50), (17, -23, 80), (0, 60, 40), (3, 1, 200), (120, 90, 20)]
    for dx, dy, n in cases:
        want = machine.succeed(f"onecurve sim ${profile} {dx} {dy} {n} | tail -1").strip()
        # "total after N reports: in (a,b) -> out (x,y)"
        wx, wy = want.split("out (")[1].rstrip(")").split(",")
        got = machine.succeed(f"uinput-probe {dx} {dy} {n}").split()
        print(f"({dx},{dy}) x{n}: kernel {got[0]},{got[1]} in {got[2]} frames  predicted {wx},{wy}")
        assert int(got[2]) == n, "frames lost"
        assert int(got[0]) == int(wx) and int(got[1]) == int(wy), "kernel output differs from the prediction"
    print(machine.succeed("cat /sys/module/onecurve/parameters/stats; dmesg | grep -i onecurve || true"))
  '';
}
