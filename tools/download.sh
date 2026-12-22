# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

if [[ ${1:-} == --help || ${1:-} == -h ]]; then
    echo 'Usage: falcon-download [HEROIC_GOG_AUTH_JSON]'
    echo 'Download Falcon Gold to local/ using your Heroic GOG login.'
    exit 0
fi
if (( $# > 1 )); then
    echo 'Usage: falcon-download [HEROIC_GOG_AUTH_JSON]' >&2
    exit 2
fi

auth=${1:-${XDG_CONFIG_HOME:-$HOME/.config}/heroic/gog_store/auth.json}
if [[ ! -s "$auth" ]]; then
    echo 'Sign in to GOG with Heroic or pass the path to its GOG auth.json.' >&2
    exit 1
fi

# Keep download manifests separate from Heroic-managed installs.
export GOGDL_CONFIG_PATH="$PWD/local"
game="$PWD/local/Falcon Gold"
if [[ -e "$game" && ! -f "$game/.gogdl-resume" ]]; then
    echo "Refusing to overwrite an existing installation at $game" >&2
    exit 1
fi

mkdir -p local
gogdl --auth-config-path "$auth" download 1443160656 --build 52095451761007213 \
    --platform windows --lang en --skip-dlcs --path "$PWD/local"

# Check the reference binaries even if GOG falls back to a newer build.
cd -- "$game"
sha256sum --check <<'EOF'
01c190669084a3047c01688303baf39329e7c68ffb576aa3a9e272da4ea428d8  FALCONCD.EXE
4c5122c4c73feb750f90ef8e6872ed60d764657b06ea8ea58540c504cead9abb  game.gld
EOF
