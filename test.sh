#!/usr/bin/env bash
# A small smoke test on real Linux, using disposable directories.
set -euo pipefail
cd -- "$(dirname -- "$0")"
bin="$PWD/mirrorfs"

work=$(mktemp -d)
src="$work/source"
mnt="$work/mount"
pid=''
mkdir -p "$src/docs" "$mnt"

cleanup() {
    local status=$?
    trap - EXIT
    set +e
    if mountpoint -q "$mnt"; then
        fusermount3 -u "$mnt"
    fi
    if [[ -n "$pid" ]]; then
        if kill -0 "$pid" 2>/dev/null; then
            kill "$pid" 2>/dev/null
        fi
        wait "$pid" 2>/dev/null
    fi
    if mountpoint -q "$mnt"; then
        echo "Mount still active: $mnt" >&2
        exit 1
    fi
    if (( status != 0 )); then
        echo "Test failed. Log: $work/mirrorfs.log" >&2
        cat "$work/mirrorfs.log" 2>/dev/null
        exit "$status"
    fi
    rm -rf -- "$work"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

printf 'Hello FUSE\n' > "$src/test.txt"
printf '0123456789' > "$src/docs/nested.txt"
printf '\x00\xff\x01' > "$src/binary.dat"

# Config belongs to the temporary fixture; the project config.txt is never changed.
printf '%s\n' "$src" > "$work/config.txt"
(cd "$work" && exec "$bin" "$mnt") > "$work/mirrorfs.log" 2>&1 &
pid=$!
for _ in {1..100}; do
    mountpoint -q "$mnt" && break
    kill -0 "$pid" 2>/dev/null || exit 1
    sleep 0.1
done
mountpoint -q "$mnt"
findmnt -n -M "$mnt" -o FSTYPE | grep -q '^fuse'
echo '[PASS] Mount FUSE'

diff -u <(ls -1A "$src" | sort) <(ls -1A "$mnt" | sort)
echo '[PASS] Directory listing'
cmp "$src/test.txt" "$mnt/test.txt"
cmp "$src/docs/nested.txt" "$mnt/docs/nested.txt"
cmp "$src/binary.dat" "$mnt/binary.dat"
echo '[PASS] Read file, nested file, binary data'

[[ "$(stat -c '%a:%s' "$src/test.txt")" == "$(stat -c '%a:%s' "$mnt/test.txt")" ]]
echo '[PASS] Metadata'

touch -d '2001-02-03 04:05:06 UTC' "$mnt/test.txt"
[[ "$(stat -c %Y "$src/test.txt")" == 981173106 ]]
touch "$mnt/touched.txt"
[[ -f "$src/touched.txt" ]]
rm "$mnt/touched.txt"
chmod 600 "$mnt/test.txt"
[[ "$(stat -c %a "$src/test.txt")" == 600 ]]
echo '[PASS] Touch (utimens) and chmod'

[[ "$(stat -f -c '%b:%S' "$src")" == "$(stat -f -c '%b:%S' "$mnt")" ]]
echo '[PASS] Disk usage (statfs)'

if cat "$mnt/missing.txt" >/dev/null 2>&1; then
    exit 1
fi
echo '[PASS] Missing file rejected'

mkdir "$work/outside"
printf 'sentinel' > "$work/outside/sentinel.txt"
ln -s "$work/outside" "$src/outside"
if cat "$mnt/outside/sentinel.txt" >/dev/null 2>&1; then
    exit 1
fi
if (printf 'blocked' > "$mnt/outside/new.txt") 2>/dev/null; then
    exit 1
fi
[[ ! -e "$work/outside/new.txt" ]]
echo '[PASS] External symbolic link rejected'

printf 'Hello' > "$mnt/new.txt"
[[ "$(cat "$src/new.txt")" == Hello ]]
printf ' FUSE' >> "$mnt/new.txt"
[[ "$(cat "$src/new.txt")" == 'Hello FUSE' ]]
printf XY | dd of="$mnt/docs/nested.txt" bs=1 seek=3 conv=notrunc status=none
[[ "$(cat "$src/docs/nested.txt")" == 012XY56789 ]]
echo '[PASS] Create, write, append and offset write'

printf 'abcdef' > "$mnt/trunc.txt"
truncate -s 3 "$mnt/trunc.txt"
[[ "$(cat "$src/trunc.txt")" == abc ]]
truncate -s 6 "$mnt/trunc.txt"
printf 'abc\x00\x00\x00' | cmp - "$src/trunc.txt"
cmp "$src/trunc.txt" "$mnt/trunc.txt"
printf 'Z' > "$mnt/trunc.txt"
[[ "$(stat -c %s "$src/trunc.txt")" == 1 ]]
[[ "$(cat "$src/trunc.txt")" == Z ]]
rm "$mnt/trunc.txt"
echo '[PASS] Truncate, extend and overwrite'

mkdir "$mnt/newdir"
[[ -d "$src/newdir" ]]
echo '[PASS] Create directory'

mv -T "$mnt/new.txt" "$mnt/newdir/renamed.txt"
[[ ! -e "$src/new.txt" ]]
[[ "$(cat "$src/newdir/renamed.txt")" == 'Hello FUSE' ]]
printf 'keep' > "$mnt/newdir/keep.txt"
mv_status=0
mv -n "$mnt/newdir/renamed.txt" "$mnt/newdir/keep.txt" || mv_status=$?
(( mv_status == 0 || mv_status == 1 ))
[[ "$(cat "$src/newdir/renamed.txt")" == 'Hello FUSE' ]]
[[ "$(cat "$src/newdir/keep.txt")" == keep ]]
echo '[PASS] Rename, move and no-clobber'

if rmdir "$mnt/newdir" 2>/dev/null; then
    exit 1
fi
rm "$mnt/newdir/renamed.txt" "$mnt/newdir/keep.txt"
[[ ! -e "$src/newdir/renamed.txt" && ! -e "$src/newdir/keep.txt" ]]
echo '[PASS] Unlink file'

rmdir "$mnt/newdir"
[[ ! -e "$src/newdir" ]]
echo '[PASS] Remove empty directory'

fusermount3 -u "$mnt"
! mountpoint -q "$mnt" || exit 1
wait "$pid"
pid=''
echo '[PASS] Unmount'
echo 'All tests passed.'
