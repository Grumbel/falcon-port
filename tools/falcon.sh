# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

if [[ ${1:-} == --help || ${1:-} == -h ]]; then
    echo 'Usage: falcon [GAME_DIRECTORY]'
    echo 'Launch Falcon 3.0 in DOSBox-X. Defaults to local/Falcon Gold.'
    exit 0
fi
if (( $# > 1 )); then
    echo 'Usage: falcon [GAME_DIRECTORY]' >&2
    exit 2
fi

game=${1:-local/Falcon Gold}
if [[ ! -s "$game/FALCONCD.EXE" || ! -s "$game/game.gld" || -e "$game/.gogdl-resume" ]]; then
    echo "Expected a complete Falcon Gold installation in $game" >&2
    echo 'Run nix run .#download or pass an installed game directory.' >&2
    exit 1
fi

cd -- "$game"
mkdir -p cloud_saves
exec dosbox-x -defaultconf -fastlaunch -exit \
    -set 'render aspect=true' \
    -c 'mount c .' \
    -c 'mount c cloud_saves -t overlay' \
    -c 'imgmount d game.gld -t iso' \
    -c 'c:' -c 'FALCONCD.EXE'
