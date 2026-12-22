# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>
set -euo pipefail

mkdir -p disc/F3CD game
printf TEST > disc/F3CD/TEST.BIN
printf BASE > game/SAVE.DAT
touch outside
# The save directory adds B and E and replaces D.
mkdir game/falcon-saves
for name in E D B; do touch "game/falcon-saves/$name.RFM"; done
for name in F C A D; do touch "game/$name.RFM"; done
genisoimage -quiet -V FALCONGOLD -o game/game.gld disc
nasm -f bin "$1" -o game/FALCONCD.EXE
export SDL_VIDEO_DRIVER=dummy SDL_AUDIO_DRIVER=dummy
printf '300 move 123 67\n400 down mouse1\nafter-open F3CD/TEST.BIN\n50 down Space\n' > mouse.txt
timeout 15s falcon-sdl3 --replay mouse.txt game
test "$(cat game/falcon-saves/SAVE.DAT)" = TEST
test "$(cat game/SAVE.DAT)" = BASE

# Missions are found in both directories, in any case and with or without
# the suffix.
for name in e F.rfm; do
    timeout 15s falcon-sdl3 --mission "$name" --snapshot 200 mission.png game
done
if falcon-sdl3 --mission missing game 2> error.log; then
    echo "Missing mission accepted" >&2
    exit 1
fi
grep -q '^No Red Flag mission MISSING.RFM' error.log
if falcon-sdl3 --mission ../outside game 2> error.log; then
    echo "Mission outside the game accepted" >&2
    exit 1
fi

# The bottom-right pixels come from different rows of the same VGA page.
nasm -f bin "$2" -o game/FALCONCD.EXE
timeout 15s falcon-sdl3 --snapshot 200 logo.png game
printf '100 down Space\n' > key.txt
timeout 15s falcon-sdl3 --replay key.txt --snapshot 300 normal.png game
test "$(magick logo.png -format '%wx%h %[hex:p{319,399}]' info:)" = '320x400 00FF00FF'
test "$(magick normal.png -format '%wx%h %[hex:p{319,199}]' info:)" = '320x200 FF0000FF'

printf MZ > game/FALCONCD.EXE
if falcon-sdl3 game 2> error.log; then
    echo "Truncated MZ accepted" >&2
    exit 1
fi
grep -qx 'Expected an MZ executable' error.log
