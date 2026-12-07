#!/usr/bin/env bash
# make-fakelib2.sh: build ShadowMount+'s fakelib2 override for a PS5 game, leaving out the backported
# libSceSaveData.native.sprx so the game uses the console's own save library.
#
#   ./make-fakelib2.sh <ps5-ip> [title-id]      (default title: PPSA02015, Death Stranding 2)
#
# Start the game first (the title screen is enough): its app0/fakelib is only reachable while it runs.
# Needs curl, python3, and make_fself.py from ps5-payload-sdk (samples/install_app/make_fself.py); point
# MAKE_FSELF at it, or set PS5_PAYLOAD_SDK. FTP_PORT defaults to 2121.
# Test hooks: FAKELIB_SRC=<dir> uses local .sprx files instead of downloading; DRY_RUN=1 skips the upload.
set -euo pipefail

IP=${1:?usage: $0 <ps5-ip> [title-id]}
TITLE=${2:-PPSA02015}
F="ftp://$IP:${FTP_PORT:-2121}"
MAKE_FSELF=${MAKE_FSELF:-${PS5_PAYLOAD_SDK:-/opt/ps5-payload-sdk}/samples/install_app/make_fself.py}
DROP=libSceSaveData.native.sprx
DEST=/data/homebrew/backports/$TITLE/fakelib2
WORK=$(mktemp -d)
mkdir -p "$WORK/src" "$WORK/out"

[ -f "$MAKE_FSELF" ] || { echo "make_fself.py not found at $MAKE_FSELF; set MAKE_FSELF" >&2; exit 1; }

list() { curl -s --max-time 10 "$F$1" | tr -d '\r'; }

if [ -n "${FAKELIB_SRC:-}" ]; then
  cp "$FAKELIB_SRC"/*.sprx "$WORK/src/"
else
  sandbox=""
  for s in $(list /mnt/sandbox/ | grep -oE "${TITLE}_[0-9]+" | sort -u); do
    list "/mnt/sandbox/$s/app0/fakelib/" | grep -q '\.sprx$' && sandbox=$s
  done
  [ -n "$sandbox" ] || { echo "no running $TITLE with an app0/fakelib found; start the game first" >&2; exit 1; }
  echo "game sandbox: /mnt/sandbox/$sandbox/app0/fakelib"
  for f in $(list "/mnt/sandbox/$sandbox/app0/fakelib/" | awk '/\.sprx$/{print $NF}'); do
    curl -s --max-time 120 "$F/mnt/sandbox/$sandbox/app0/fakelib/$f" -o "$WORK/src/$f"
  done
fi

[ -f "$WORK/src/$DROP" ] || echo "warning: this game's fakelib has no $DROP, so this fix may not apply to it" >&2

# fpkg installs keep fakelib as plain ELF (and ftpsrv also hands out SELFs decrypted), which the kernel refuses
# from /data, so plain ELFs get wrapped as fake-signed SELFs; exFAT-dump SELFs are used as they are.
n=0
for f in "$WORK"/src/*.sprx; do
  name=$(basename "$f")
  if [ "$name" = "$DROP" ]; then echo "leaving out $name"; continue; fi
  magic=$(od -An -tx1 -N4 "$f" | tr -d ' \n')
  case $magic in
    7f454c46) python3 "$MAKE_FSELF" "$f" "$WORK/out/$name" >/dev/null; echo "wrapped $name as a fake-signed SELF" ;;
    4f153d1d) cp "$f" "$WORK/out/$name"; echo "$name is already a SELF" ;;
    *) echo "$name: unknown format ($magic), stopping" >&2; exit 1 ;;
  esac
  n=$((n + 1))
done
[ "$n" -gt 0 ] || { echo "nothing to put in fakelib2" >&2; exit 1; }

if [ -n "${DRY_RUN:-}" ]; then echo "dry run, not uploading: $WORK/out"; exit 0; fi

for f in "$WORK"/out/*.sprx; do
  name=$(basename "$f")
  curl -s --max-time 120 --ftp-create-dirs -T "$f" "$F$DEST/$name"
  # read it back raw: "*SELF" turns off ftpsrv's on-the-fly SELF decryption, and is ignored by other servers
  curl -s --max-time 120 -Q "*SELF" "$F$DEST/$name" -o "$WORK/check"
  cmp -s "$f" "$WORK/check" && echo "uploaded $DEST/$name" || { echo "upload of $name did not verify" >&2; exit 1; }
done
echo "done. Close the game and start it again; ShadowMount's /data/shadowmount/debug.log should show"
echo "  [FAKELIB] fakelib2 mounted for $TITLE. To undo, delete $DEST."
