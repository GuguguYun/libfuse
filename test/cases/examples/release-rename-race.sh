#!/usr/bin/env bash
# GROUP: examples
# Like release-unlink-race (issue #746), for a rename onto the file: RELEASE
# and RENAME sent back to back must not leave the hidden file behind, which is
# only triggered when nullpath_ok is set.

. "$TEST_LIB/common.sh"

fuse_mount test/release_unlink_race >/dev/null

# The filesystem mirrors the real tree, so the mount's view of a directory
# is that directory prefixed with the mountpoint.
race_dir=$TEST_TMP/race
mkdir "$race_dir"

: >"$TEST_MNT$race_dir/newfile"
racefile=$TEST_MNT$race_dir/racefile
: >"$racefile"
mv "$TEST_MNT$race_dir/newfile" "$racefile"

# Slow CI pipelines need this for the rename to finish processing.
sleep 3

_assert_listdir "$race_dir" racefile

fuse_umount
