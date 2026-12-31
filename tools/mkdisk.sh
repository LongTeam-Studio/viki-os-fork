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
# ★ SysV Init: /sbin/init 换成 busybox-static (静态，无 lib 依赖)
# kernel.c 里 a0="init" → busybox 看 argv[0] basename "init" → 跑 init applet
debugfs -w -R "write $PRE/busybox-static      /sbin/init"        "$IMG"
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

echo "[mkdisk] /etc/inittab + /etc/init.d/rcS..."
_TMP_INITAB=$(mktemp)
cat > "$_TMP_INITAB" <<'INITTAB'
::sysinit:/etc/init.d/rcS
::respawn:-/bin/sh
INITTAB
debugfs -w -R "write $_TMP_INITAB /etc/inittab" "$IMG"
rm -f "$_TMP_INITAB"

debugfs -w -R "mkdir /etc/init.d" "$IMG" 2>/dev/null || true
_TMP_RCS=$(mktemp)
cat > "$_TMP_RCS" <<'RCS'
#!/bin/sh
echo "VIKI-OS: rcS running"
RCS
debugfs -w -R "write $_TMP_RCS /etc/init.d/rcS" "$IMG"
rm -f "$_TMP_RCS"

debugfs -w -R "set_inode_field /etc/init.d/rcS mode 0100755" "$IMG" 2>/dev/null || true

echo "[mkdisk] chmod 0755 on binaries..."
debugfs -w -R "set_inode_field /bin/busybox    mode 0100755" "$IMG" 2>/dev/null || true
debugfs -w -R "set_inode_field /bin/busybox_dyn mode 0100755" "$IMG" 2>/dev/null || true
debugfs -w -R "set_inode_field /sbin/init      mode 0100755" "$IMG" 2>/dev/null || true

echo "[mkdisk] fixing link_count via e2fsck -fy (debugfs ln doesn't increment)..."
e2fsck -fy "$IMG" 2>&1 | tail -5

echo "[mkdisk] verify..."
e2fsck -fn "$IMG" 2>&1 | tail -3

echo "[mkdisk] done: $(du -h "$IMG" | cut -f1) $IMG"
