#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PRE="$SCRIPT_DIR/prebuilt"
IMG="$SCRIPT_DIR/disk.std.img"
SIZE_MB=32

echo "[mkdisk] creating $IMG (${SIZE_MB}MB)..."
rm -f "$IMG"
dd if=/dev/zero of="$IMG" bs=1M count=$SIZE_MB status=none
mkfs.ext2 -b 4096 -I 256 -q -F "$IMG"

echo "[mkdisk] directories..."
for d in bin sbin lib etc var usr; do
    debugfs -w -R "mkdir /$d" "$IMG" 2>/dev/null || true
done

echo "[mkdisk] init + busybox..."
debugfs -w -R "write $PRE/init.elf          /sbin/init"        "$IMG"
debugfs -w -R "write $PRE/busybox-static    /bin/busybox"      "$IMG"
debugfs -w -R "write $PRE/busybox-dynamic   /bin/busybox_dyn"  "$IMG"

echo "[mkdisk] lib/*.so..."
for f in "$PRE"/lib/*.so*; do
    bn=$(basename "$f")
    debugfs -w -R "write $f /lib/$bn" "$IMG"
done

echo "[mkdisk] /bin hardlinks → busybox (readlink unsupported in kernel)..."
for app in sh ls cat echo rm mkdir touch true false pwd sleep uname uptime \
           cp mv ln head tail grep sed awk find xargs wc sort uniq; do
    debugfs -w -R "ln /bin/busybox /bin/$app" "$IMG" 2>/dev/null || true
done

echo "[mkdisk] chmod 0755 on binaries..."
debugfs -w -R "set_inode_field /bin/busybox    mode 0100755" "$IMG" 2>/dev/null || true
debugfs -w -R "set_inode_field /bin/busybox_dyn mode 0100755" "$IMG" 2>/dev/null || true
debugfs -w -R "set_inode_field /sbin/init      mode 0100755" "$IMG" 2>/dev/null || true

echo "[mkdisk] fixing link_count via e2fsck -fy (debugfs ln doesn't increment)..."
e2fsck -fy "$IMG" 2>&1 | tail -5

echo "[mkdisk] verify..."
e2fsck -fn "$IMG" 2>&1 | tail -3

echo "[mkdisk] done: $(du -h "$IMG" | cut -f1) $IMG"
