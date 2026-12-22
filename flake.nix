# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

{
  description = "Falcon 3.0 Gold for Linux and DOSBox-X reference";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
  inputs.opl3 = {
    url = "github:nukeykt/Nuked-OPL3/765ec962e473aeb767e4cba74ffdc8f588ffbfe8";
    flake = false;
  };

  outputs = { self, nixpkgs, opl3, ... }:
    let
      forLinux = nixpkgs.lib.genAttrs [ "x86_64-linux" "aarch64-linux" ];
    in {
      checks = forLinux (system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          packages = self.packages.${system};
        in {
          inherit (packages) download extract falcon;
          host = pkgs.runCommand "falcon-host-test" {
            nativeBuildInputs = [ packages.falcon-sdl3 pkgs.cdrkit pkgs.nasm pkgs.imagemagick ];
          } ''
            bash ${./tests/check.sh} ${./tests/host.asm} ${./tests/vga.asm}
            touch "$out"
          '';
        });

      packages = forLinux (system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          unicorn = pkgs.unicorn.overrideAttrs (old: {
            patches = (old.patches or [ ]) ++ [ ./nix/unicorn-x86-interrupt.patch ];
            # Unicorn’s memory test opens an ARM64 engine.
            cmakeFlags = old.cmakeFlags ++ [ "-DUNICORN_ARCH=x86;aarch64" ];
          });
        in rec {
          falcon-sdl3 = pkgs.stdenv.mkDerivation {
            pname = "falcon-sdl3";
            version = "0.1.0";
            src = ./src;
            strictDeps = true;
            nativeBuildInputs = [ pkgs.pkg-config ];
            buildInputs = [ pkgs.sdl3 unicorn ];
            buildPhase = ''
              runHook preBuild
              "$CC" -std=c17 -Wall -Wextra $(pkg-config --cflags sdl3 unicorn) \
                -I${opl3} -o falcon-sdl3 ${opl3}/opl3.c \
                main.c replay.c dos.c ems.c mz.c vga.c sound.c \
                $(pkg-config --libs sdl3 unicorn)
              runHook postBuild
            '';
            installPhase = ''
              runHook preInstall
              install -Dm755 falcon-sdl3 "$out/bin/falcon-sdl3"
              runHook postInstall
            '';
            meta.mainProgram = "falcon-sdl3";
          };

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

          default = falcon-sdl3;
        });
    };
}
