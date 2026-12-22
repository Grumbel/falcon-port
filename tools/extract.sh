# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

if [[ ${1:-} == --help || ${1:-} == -h ]]; then
    echo 'Usage: falcon-extract [OFFLINE_INSTALLER [DESTINATION]]'
    echo 'Extract GOG Falcon Gold 3.05 (28044) to local/Falcon Gold.'
    exit 0
fi
if (( $# > 2 )); then
    echo 'Usage: falcon-extract [OFFLINE_INSTALLER [DESTINATION]]' >&2
    exit 2
fi
installer=${1:-../setup_falcon_gold_3.05_(28044).exe}
dest=${2:-local/Falcon Gold}
if [[ ! -f "$installer" ]]; then
    echo "Missing GOG offline installer: $installer" >&2
    exit 1
fi
if [[ -e "$dest" || -L "$dest" ]]; then
    echo "Refusing to overwrite $dest. Specify a new destination." >&2
    exit 1
fi
parent=$(dirname -- "$dest")
mkdir -p -- "$parent"
tmp=$(mktemp -d -- "$parent/.falcon-XXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
innoextract --silent --output-dir "$tmp" -- "$installer"
(cd -- "$tmp" && sha256sum --check "$reference")
mv -T -- "$tmp" "$dest"
trap - EXIT
