#!/bin/bash
# Install dist/rmanki-appload.tar.gz on the tablet over ssh. Never runs on its own: invoke it yourself.
# Usage: scripts/install-device.sh [--dry-run] [host]    (default root@10.11.99.1)
set -e
R=$(cd "$(dirname "$0")/.." && pwd)
DRY=; [ "$1" = --dry-run ] && { DRY=echo; shift; }
HOST=${1:-root@10.11.99.1}
TAR=$R/dist/rmanki-appload.tar.gz
APPS=/home/root/xovi/exthome/appload   # from vendor/rm-appload/README.MD
[ -f "$TAR" ] || { echo "missing $TAR: run scripts/package-appload.sh" >&2; exit 1; }
$DRY scp "$TAR" "$HOST:/tmp/rmanki-appload.tar.gz"
# rm only our own folder (rmanki-offline; the older "rmanki" app is a different install and is left alone); the data dir (/home/root/.local/share/rmanki) is never touched
$DRY ssh "$HOST" "mkdir -p $APPS /home/root/anki-import && rm -rf $APPS/rmanki-offline && tar -C $APPS -xzf /tmp/rmanki-appload.tar.gz && rm /tmp/rmanki-appload.tar.gz && chmod +x $APPS/rmanki-offline/backend/anki.sh $APPS/rmanki-offline/backend/entry"
echo "Installed. Open AppLoad (reopen it or restart xochitl via the XOVI reload) and look for 'Anki'."
