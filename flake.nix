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
          viewer = pkgs.runCommandCC "falcon-viewer-test" {
            nativeBuildInputs = [ packages.viewer pkgs.imagemagick ];
            SDL_VIDEO_DRIVER = "offscreen";
            LIBGL_ALWAYS_SOFTWARE = "1";
            MESA_SHADER_CACHE_DISABLE = "true";
            MESA_GL_VERSION_OVERRIDE = "3.3";
            MESA_GLES_VERSION_OVERRIDE = "2.0";
            __EGL_VENDOR_LIBRARY_FILENAMES = "${pkgs.mesa}/share/glvnd/egl_vendor.d/50_mesa.json";
          } ''
            "$CC" -std=c17 -Wall -Wextra -UNDEBUG -I${./src} \
              ${./src/model.c} ${./src/model_view.c} ${./src/model_raster.c} ${./tests/model.c} -o test-model
            ./test-model
            falcon-viewer --list .
            check_trace() {
              trace=$1
              shift
              falcon-viewer --player-trace "$trace" --list .
              for change in "$@"; do
                sed "$change" "$trace" > bad.trace
                if falcon-viewer --player-trace bad.trace --list .; then
                  echo "Accepted mismatched $trace after $change"
                  exit 1
                fi
              done
            }
            check_trace player.trace \
              's/0051/0052/' 's/004f/005f/' 's/0001 0017/0009 0017/' 's/005f$//'
            check_trace packets.trace \
              's/00530115/00530113/' 's/00670114/00650114/' 's/00b3$/00b4/' \
              's/01550053/01560053/' 's/009e00ef/009e00ee/'
            for api in "" --gles2; do
              falcon-viewer $api --hide-ui --palette --snapshot frame.png .
              test "$(magick frame.png -format '%wx%h %[hex:p{576,384}]' info:)" = '1152x768 FF0000FF'
              falcon-viewer $api --player-trace player.trace --hide-ui --palette --snapshot trace.png .
              test "$(magick trace.png -format '%[hex:p{576,384}]' info:)" = 'FF0000FF'
              falcon-viewer $api --player-trace packets.trace --hide-ui --palette --snapshot dos.png .
              test "$(magick dos.png -format '%[hex:p{576,384}]' info:)" = '0000FFFF'
            done
            touch "$out"
          '';
          native = pkgs.runCommandCC "falcon-native-test" {
            nativeBuildInputs = [ pkgs.pkg-config ];
            inherit (packages.falcon-sdl3) buildInputs;
            SDL_VIDEO_DRIVER = "offscreen";
            LIBGL_ALWAYS_SOFTWARE = "1";
            MESA_SHADER_CACHE_DISABLE = "true";
            __EGL_VENDOR_LIBRARY_FILENAMES = "${pkgs.mesa}/share/glvnd/egl_vendor.d/50_mesa.json";
          } ''
            "$CC" -std=c17 -Wall -Wextra -UNDEBUG $(pkg-config --cflags sdl3 epoxy unicorn) -I${./src} \
              ${./tests/native.c} ${./src}/{native,glutil,scene,vga,panorama,cpu,ems}.c \
              $(pkg-config --libs sdl3 epoxy unicorn) -lm -o test-native
            ./test-native
            touch "$out"
          '';
          joystick = pkgs.runCommandCC "falcon-joystick-test" {
            nativeBuildInputs = [ pkgs.pkg-config ];
            buildInputs = [ pkgs.sdl3 ];
          } ''
            "$CC" -std=c17 -Wall -Wextra -UNDEBUG $(pkg-config --cflags sdl3) -I${./src} \
              ${./tests/joystick.c} ${./src/joystick.c} $(pkg-config --libs sdl3) -o test-joystick
            ./test-joystick
            touch "$out"
          '';
          sound = pkgs.runCommandCC "falcon-sound-test" {
            nativeBuildInputs = [ pkgs.pkg-config ];
            inherit (packages.falcon-sdl3) buildInputs;
          } ''
            "$CC" -std=c17 -Wall -Wextra -UNDEBUG $(pkg-config --cflags sdl3 unicorn) -I${./src} -I${opl3} \
              ${./tests/sound.c} ${./src}/{sound,clock}.c ${opl3}/opl3.c \
              $(pkg-config --libs sdl3 unicorn) -lm -o test-sound
            SDL_AUDIO_DRIVER=dummy ./test-sound
            touch "$out"
          '';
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
          viewer = pkgs.stdenv.mkDerivation {
            pname = "falcon-viewer";
            version = "0.1.0";
            src = ./src;
            strictDeps = true;
            nativeBuildInputs = [ pkgs.pkg-config ];
            buildInputs = [ pkgs.sdl3 pkgs.libepoxy pkgs.freetype ];
            buildPhase = ''
              runHook preBuild
              "$CC" -std=c17 -Wall -Wextra $(pkg-config --cflags sdl3 epoxy freetype2) \
                -DVIEWER_FONT='"${pkgs.dejavu_fonts}/share/fonts/truetype/DejaVuSansMono.ttf"' \
                -o falcon-viewer model.c model_view.c model_raster.c glutil.c viewer/main.c viewer/render.c viewer/trace.c \
                $(pkg-config --libs sdl3 epoxy freetype2) -lm
              runHook postBuild
            '';
            installPhase = ''
              install -Dm755 falcon-viewer "$out/bin/falcon-viewer"
            '';
            meta.mainProgram = "falcon-viewer";
          };

          falcon-sdl3 = pkgs.stdenv.mkDerivation {
            pname = "falcon-sdl3";
            version = "0.1.0";
            src = ./src;
            strictDeps = true;
            nativeBuildInputs = [ pkgs.pkg-config ];
            buildInputs = [ pkgs.sdl3 pkgs.libepoxy pkgs.openxr-loader pkgs.libx11 unicorn ];
            buildPhase = ''
              runHook preBuild
              "$CC" -std=c17 -Wall -Wextra $(pkg-config --cflags sdl3 epoxy openxr x11 unicorn) \
                -I${opl3} -o falcon-sdl3 ${opl3}/opl3.c \
                main.c cpu.c native.c panorama.c vr.c scene.c glutil.c clock.c joystick.c replay.c mission.c player_trace.c dos.c ems.c mz.c vga.c sound.c \
                $(pkg-config --libs sdl3 epoxy openxr x11 unicorn) -lm
              runHook postBuild
            '';
            installPhase = ''
              runHook preInstall
              install -Dm755 falcon-sdl3 "$out/bin/falcon-sdl3"
              runHook postInstall
            '';
            # SteamVR's runtime needs these, see load_runtime_libraries.
            postFixup = ''
              patchelf --add-rpath ${pkgs.lib.makeLibraryPath [ pkgs.libuuid pkgs.libglvnd pkgs.vulkan-loader ]} \
                "$out/bin/falcon-sdl3"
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
