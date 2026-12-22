# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

{
  description = "Falcon 3.0 Gold DOSBox-X reference for the Linux port";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { nixpkgs, ... }:
    let
      forLinux = nixpkgs.lib.genAttrs [ "x86_64-linux" "aarch64-linux" ];
    in {
      packages = forLinux (system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
        in rec {
          falcon = pkgs.writeShellApplication {
            name = "falcon";
            runtimeInputs = [ pkgs.coreutils pkgs.dosbox-x ];
            text = builtins.readFile ./tools/falcon.sh;
          };

          extract = pkgs.writeShellApplication {
            name = "falcon-extract";
            runtimeInputs = [ pkgs.coreutils pkgs.innoextract ];
            runtimeEnv.reference = ./tools/reference.sha256;
            text = builtins.readFile ./tools/extract.sh;
          };

          download = pkgs.writeShellApplication {
            name = "falcon-download";
            runtimeInputs = [ pkgs.coreutils pkgs.gogdl ];
            runtimeEnv.reference = ./tools/reference.sha256;
            text = builtins.readFile ./tools/download.sh;
          };

          default = falcon;
        });
    };
}
