{
  description = "OneCurve: one mouse curve, bit-identical on Windows (Raw Accel) and Linux";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { self, nixpkgs }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAll = f: nixpkgs.lib.genAttrs systems (s: f nixpkgs.legacyPackages.${s});
    in
    {
      packages = forAll (pkgs: rec {
        onecurve = pkgs.callPackage ./nix/cli.nix { src = self; };
        default = onecurve;
        kmod = pkgs.linuxPackages.callPackage ./nix/kmod.nix { src = self; };
      });
      nixosModules.default = import ./nix/module.nix self;
    };
}
