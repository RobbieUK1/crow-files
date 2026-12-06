#!/bin/sh
D=$(dirname "$0")
IN=$(cat)
echo "$* $IN" >> "$D/calls.log"
# gh repo clone OWNER/NAME DIR -- --quiet: a copy of a local project
# ($FAKE_GH_BARE), whose origin still reads as GitHub but fetches locally.
if [ "$1 $2" = "repo clone" ]; then
  [ "$3" = me/fail ] && { echo "GraphQL: Could not resolve to a Repository" >&2; exit 1; }
  git clone --quiet "$FAKE_GH_BARE" "$4" || exit 1
  git -C "$4" remote set-url origin "https://github.com/$3.git"
  git -C "$4" config "url.$FAKE_GH_BARE.insteadOf" "https://github.com/$3.git"
  exit 0
fi
notfound() { echo "gh: Not Found (HTTP 404)" >&2; exit 1; }
case "$4" in
  repos/me/GitHub-Index)
    [ -e "$D/index-exists" ] || notfound
    if [ -e "$D/index-public" ]; then echo '{"private":false}'; else echo '{"private":true}'; fi ;;
  user/repos) touch "$D/index-exists"; echo '{}' ;;
  repos/me/GitHub-Index/contents/README.md)
    if [ "$3" = GET ]; then
      [ -e "$D/readme" ] || notfound
      printf '{"sha":"abc123","content":"%s"}\n' "$(cat "$D/readme")"
    else
      echo "$IN" | sed -n 's/.*"content":"\([^"]*\)".*/\1/p' > "$D/readme"; echo '{}'
    fi ;;
  repos/me/broken*) [ "$3" = GET ] && { echo "{}"; exit 0; }; echo "gh: Validation Failed (HTTP 422)" >&2; exit 1 ;;
  repos/me/frozen) echo '{"private":true,"archived":true}' ;;
  repos/me/secret)
    if [ "$3" = GET ]; then echo '{"private":true,"archived":false}'; else echo '{}'; fi ;;
  repos/me/*) echo '{}' ;;
  *) exit 9 ;;
esac
