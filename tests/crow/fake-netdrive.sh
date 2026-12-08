#!/bin/sh
# crow-files: a stand-in for crow-netdrive in the window tests (never the
# real /etc/fstab, never pkexec). FAKE_NETDRIVE_DIR holds its log, the drive
# list, and the folder an added drive "appears" at.
d="${FAKE_NETDRIVE_DIR:?}"
echo "$*" >> "$d/calls.log"
list="$d/list.json"
mp="$d/mnt/photos"
case "$1" in
list)
    if [ -f "$list" ]; then cat "$list"; else echo '{"drives":[],"others":[],"keys":[]}'; fi ;;
shares)
    echo '{"ok":true,"shares":["Family Photos","plex"]}' ;;
add)
    cat > "$d/request.json"
    mkdir -p "$mp"
    printf '{"drives":[{"id":"photos","name":"Photos","kind":"smb","source":"//nas.local/Family Photos","mountPoint":"%s","connected":true,"drive":{"kind":"smb","name":"Photos","server":"nas.local","path":"Family Photos","user":"robin","domain":"","port":0,"identityFile":""}}],"others":[],"keys":[]}\n' "$mp" > "$list"
    printf '{"ok":true,"id":"photos","name":"Photos","mountPoint":"%s"}\n' "$mp" ;;
edit)
    cat > "$d/edit.json"
    printf '{"ok":true,"id":"%s","name":"Changed","mountPoint":"%s"}\n' "$2" "$mp" ;;
remove)
    rm -f "$list"
    printf '{"ok":true,"id":"%s","mountPoint":"%s"}\n' "$2" "$mp" ;;
*)
    exit 2 ;;
esac
