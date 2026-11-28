{
  description = "OneCurve: one mouse curve, bit-identical on Windows (Raw Accel) and Linux";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { self, nixpkgs }:
    let
      systems = [ "x86_64-linux" ];
      forAll = f: nixpkgs.lib.genAttrs systems (s: f nixpkgs.legacyPackages.${s});
    in
    {
      packages = forAll (pkgs: rec {
        onecurve = pkgs.callPackage ./nix/cli.nix { src = self; };
        default = onecurve;
        kmod = pkgs.linuxPackages.callPackage ./nix/kmod.nix { src = self; };
      });
      checks = forAll (pkgs: {
        tests = pkgs.callPackage ./nix/cli.nix { src = self; runTests = true; };
        kmod = pkgs.linuxPackages.callPackage ./nix/kmod.nix { src = self; };
      } // nixpkgs.lib.mapAttrs' (n: kp: nixpkgs.lib.nameValuePair "vm-${n}" (import ./tests/vm/test.nix { inherit pkgs self; kernelPackages = kp; })) {
        "6_1" = pkgs.linuxPackages_6_1;
        "6_6" = pkgs.linuxPackages_6_6;
        "6_12" = pkgs.linuxPackages_6_12;
        latest = pkgs.linuxPackages_latest;
      });
      nixosModules.default = import ./nix/module.nix self;
    };
}
