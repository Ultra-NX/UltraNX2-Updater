#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Tests the updater on the host. Needs gcc, python3, unzip, json-c, minizip and
# OpenSSL.
#   sh test.sh KAIHEN_20261201.1_ZIP KAIHEN_1.0.0_ZIP [general|1.0.0]
# The last argument runs one of the two parts, which can run at the same time in
# two containers.
set -eu
official=$(realpath "$1")
current=$(realpath "$2")
part=${3:-all}
cd "$(dirname "$0")"
here=$PWD
work=$(mktemp -d)
gcc -std=gnu11 -g -O1 -Wall -Wextra -Wno-deprecated-declarations \
    -Wno-format-truncation -DHOST_TEST -DSD_ROOT='"sd"' -Itests -o "$work/test" \
    tests/host_test.c source/ui.c source/update.c source/http.c -lminizip -ljson-c -lcrypto -lz -lm
cd "$work"
mkdir -p release sd/kaihen/bin/hen sd/kaihen/plugins sd/switch
compare() {
    result=$(./test compare "$1" "$2")
    [ "$result" = "$3" ] || { echo "FAILED: compare $1 $2: $result"; exit 1; }
}
compare 1.1-RC1 1.1-RC2 -1
compare 1.1-RC2 1.1-RC2x -1
compare 1.1-RC2x 1.1-R1 -1
compare 1.1-RC3 1.1-R1 -1
compare 1.1-R1 1.1-R1x -1
compare 1.1-R1x 1.1-R2+ -1
compare 1.1-R2+ 1.1-R3 -1
compare 1.1-R3 1.1-R3+ -1
echo "ok: UltraNX2 version comparison"
python3 "$here/tests/test_server.py" make-release "$official" 1.0.2 release > /dev/null
python3 "$here/tests/test_server.py" serve release 18099 > /dev/null 2>&1 &
server=$!
trap 'kill $server; rm -rf "$work"' EXIT
sleep 1

reset() {
    echo '{"version": "1.0.0"}' > sd/kaihen/system.json
    echo old > sd/kaihen/bin/hen/main
    echo keep > sd/kaihen/plugins/mine.nso
    echo mine > sd/hbmenu.nro
    echo mine > sd/switch/ounceshell.nro
}
# expect NAME TEXT: runs the update; its last line must contain the text.
expect() {
    result=$(./test update http://127.0.0.1:18099 | tail -1)
    check "$@"
}
# The same with the apps, or with only the apps.
expect_with_apps() {
    result=$(./test update-with-apps http://127.0.0.1:18099 | tail -1)
    check "$@"
}
expect_apps() {
    result=$(./test apps http://127.0.0.1:18099 | tail -1)
    check "$@"
}
# The same for the zips on the SD card's root.
expect_list() {
    result=$(./test list | tail -1)
    check "$@"
}
# expect_zip NAME ZIP keep|delete TEXT
expect_zip() {
    result=$(./test zip "$2" "$3" | tail -1)
    check "$1" "$4"
}
check() {
    case "$result" in
        *"$2"*) echo "ok: $1" ;;
        *) echo "FAILED: $1: $result"; exit 1 ;;
    esac
    [ ! -e sd/kaihen/ultranx2-updater ] || { echo "FAILED: $1: files left over"; exit 1; }
}
unchanged() {
    [ "$(cat sd/kaihen/bin/hen/main)" = old ] || { echo "FAILED: HEN changed"; exit 1; }
    grep -q '"1.0.0"' sd/kaihen/system.json
}

if [ "$part" != 1.0.0 ]; then
reset
expect "installs a newer release" 'result 3 version 1.0.2 locked 1 error ""'
mkdir check
(cd check && unzip -q ../release/kaiHEN-1.0.2.zip)
cmp check/bootstrap.bin sd/kaihen/bin/bootstrap.bin
cmp check/bootstrap.bin sd/kaihen/bootstrap.bin
diff -r check/sdcard/kaihen sd/kaihen | grep -v '^Only in sd' && { echo "FAILED: files differ"; exit 1; }
[ "$(cat sd/kaihen/plugins/mine.nso)" = keep ]
[ "$(cd sd && find . -type f -not -path './kaihen/*' | sort | xargs echo)" = "./hbmenu.nro ./switch/ounceshell.nro" ]
[ "$(cat sd/hbmenu.nro sd/switch/ounceshell.nro | sort -u)" = mine ]
echo "ok: changes only kaiHEN's own files"
expect "is up to date afterwards" 'result 1 version 1.0.2'

# installed VERSION TEXT: what the update to 1.0.2 does with it.
installed() {
    reset
    echo "{\"version\": \"$1\"}" > sd/kaihen/system.json
    expect "$1 is installed" "$2"
}
installed 20261201 'result 3 version 1.0.2'
installed 20261201.1 'result 3 version 1.0.2'
installed 0.9.9 'result 3 version 1.0.2'
installed dev 'result 3 version 1.0.2'
installed 1.0.10 'result 1 version 1.0.2'
installed 1.1.0 'result 1 version 1.0.2'
installed 2.0.0 'result 1 version 1.0.2'

rm -rf sd/*
mkdir -p sd/kaihen/bin/hen sd/kaihen/plugins sd/switch
reset
cp release/kaiHEN-1.0.2.zip sd/switch
echo other > sd/kaiHEN-1.0.1.zip
(cd sd && python3 -m zipfile -c kaiHEN-notes.zip hbmenu.nro)
expect_list "finds no zip outside the root or without kaiHEN" 'count 0'
python3 "$here/tests/test_server.py" make-release "$official" 1.0.3 sd > /dev/null
python3 "$here/tests/test_server.py" make-release "$official" 1.0.10 sd > /dev/null
mv sd/kaiHEN-1.0.10.zip "sd/any name.ZIP"
python3 - "$official" <<'EOF'
import sys, zipfile
# The kaihen folder in other places, and a zip of another kaiHEN.
with zipfile.ZipFile("release/kaiHEN-1.0.2.zip") as a, \
        zipfile.ZipFile("sd/bare.zip", "w") as bare, zipfile.ZipFile("sd/deep.zip", "w") as deep:
    for e in a.infolist():
        d = a.read(e)
        deep.writestr("a/b/" + e.filename, d)
        if e.filename.startswith("sdcard/"): bare.writestr(e.filename[7:], d)
        if e.filename == "bootstrap.bin":
            bare.writestr("kaihen/bin/bootstrap.bin", d)
            bare.writestr("kaihen/bootstrap.bin", d)
            bare.writestr(e.filename, d)
with zipfile.ZipFile(sys.argv[1]) as a, zipfile.ZipFile("sd/old.zip", "w") as old:
    for e in a.infolist():
        d = a.read(e)
        if e.filename.endswith("system.json"):
            d = b'{"version": "20261130"}'
        old.writestr(e, d)
EOF
result=$(./test list | grep '^\[' | sort | xargs -d '\n' echo)
check "lists every kaiHEN zip by its contents" "[any name.ZIP] 1.0.10 latest apps [bare.zip] 1.0.2 apps [deep.zip] 1.0.2 apps [kaiHEN-1.0.3.zip] 1.0.3 apps [old.zip] 20261130 older apps"
result=$(./test list | grep '^\[' | head -1)
check "puts the latest first" 'any name.ZIP'
for name in bare deep; do
    expect_zip "installs $name.zip and keeps it" $name.zip keep 'result 3 version 1.0.2 locked 1 error ""'
    [ -e sd/$name.zip ]
    cmp check/bootstrap.bin sd/kaihen/bin/bootstrap.bin
    cmp check/bootstrap.bin sd/kaihen/bootstrap.bin
    diff -r check/sdcard/kaihen sd/kaihen | grep -v '^Only in sd' && { echo "FAILED: files differ"; exit 1; }
    reset
done
expect_zip "installs an older one" old.zip keep 'result 3 version 20261130 locked 1 error ""'
before=$(ls sd/*.zip sd/*.ZIP | sort -u | wc -l)
expect_zip "installs the chosen zip and deletes it" kaiHEN-1.0.3.zip delete 'result 3 version 1.0.3 '
[ ! -e sd/kaiHEN-1.0.3.zip ]
[ "$(ls sd/*.zip sd/*.ZIP | sort -u | wc -l)" = $((before - 1)) ]
[ "$(cat sd/hbmenu.nro sd/switch/ounceshell.nro | sort -u)" = mine ]
echo "ok: deletes only that zip"
reset
python3 - <<'EOF'
import zipfile
path = "sd/deep.zip"
at = zipfile.ZipFile(path).getinfo("a/b/sdcard/kaihen/bin/hen/main").header_offset + 5000
with open(path, "r+b") as f:
    f.seek(at); byte = f.read(1); f.seek(at); f.write(bytes([byte[0] ^ 255]))
EOF
expect_zip "refuses a damaged zip and keeps it" deep.zip delete 'could not be unpacked'
[ -e sd/deep.zip ]
unchanged

# Plugins: in a folder each, or all loose in a kaiHEN before that.
python3 - <<'EOF'
import zipfile
def build(target, folders, plugins):
    with zipfile.ZipFile("release/kaiHEN-1.0.2.zip") as a, zipfile.ZipFile(target, "w") as b:
        for e in a.infolist():
            d = a.read(e).replace(b"toolbox.json", b"____________")
            # The second t must not hide the name.
            if e.filename == "bootstrap.bin" and folders: d += b"ttoolbox.json"
            b.writestr(e, d)
        for name, text in plugins.items(): b.writestr("sdcard/kaihen/plugins/" + name, text)
build("new.zip", True, {"a/a.nso": "new a", "a/toolbox.json": "{}", "b/B.NSO": "new b", "b/toolbox.json": "{}",
    "mine/mine.nso": "new mine", "mine/flags/manual.flag": ""})
build("old.zip", False, {"c.nso": "new c"})
EOF
plugins() {
    rm -rf sd/*
    mkdir -p sd/kaihen/bin/hen sd/kaihen/plugins/a sd/switch
    reset
    cp "$1.zip" "sd/$1.zip"
    (
        cd sd/kaihen/plugins
        echo '{"load_priority": 7}' > a/toolbox.json
        mkdir -p a/flags
        : > a/flags/manual.flag
        echo old > a/a.nso
    )
}
# files TEXT: each file in the plugins folder with its contents.
files() {
    result=$(cd sd/kaihen/plugins && find . -type f | LC_ALL=C sort | while read -r f; do
        printf '%s=%s ' "${f#./}" "$(cat "$f")"; done)
    [ "$result" = "$2 " ] || { echo "FAILED: $1: $result"; exit 1; }
    echo "ok: $1"
}
plugins new
echo older > sd/kaihen/plugins/a.nso
expect_zip "installs plugin folders" new.zip keep 'result 3 version 1.0.2 locked 1 error ""'
files "replaces loose plugins, and keeps the others and the settings" \
    'a/a.nso=new a a/flags/manual.flag= a/toolbox.json={"load_priority": 7} b/B.NSO=new b b/toolbox.json={} mine/mine.nso=new mine'

older() {
    plugins old
    (
        cd sd/kaihen/plugins
        mkdir c d e f .hidden layeredfs empty
        echo old > c/c.nso
        echo old > d/d.nso
        echo package > d/d.nsp
        echo '{"auto_start": false, "load_priority": 3}' > d/toolbox.json
        echo old > e/e.nso
        echo newer > e.nso
        echo old > f/f.nso
        echo 'not json' > f/toolbox.json
        echo old > .hidden/.hidden.nso
        echo old > layeredfs/layeredfs.nso
    )
}
older
expect_zip "installs a kaiHEN without plugin folders" old.zip keep 'result 3 version 1.0.2 locked 1 error ""'
files "takes the plugins out of their folders, but not one that is turned off" \
    '.hidden/.hidden.nso=old a/a.nso=old a/flags/manual.flag= a/toolbox.json={"load_priority": 7} c.nso=new c d.nso=old d/d.nsp=package d/toolbox.json={"auto_start": false, "load_priority": 3} e.nso=newer e/e.nso=old f.nso=old f/toolbox.json=not json layeredfs/layeredfs.nso=old mine.nso=keep'
older
echo file > sd/kaihen/lib
rm -rf before
cp -r sd before
expect_zip "puts the plugins back after a failure" old.zip keep 'The old ones were put back'
find sd before -type d -empty -delete
diff -r before sd
echo "ok: no plugin has moved"
rm -rf before

rm -rf sd/*
mkdir -p sd/kaihen/bin/hen sd/kaihen/plugins sd/switch
reset
# A file where a folder is needed stops the installation halfway.
echo file > sd/kaihen/lib
cp -r sd before
expect "puts the old files back" 'The old ones were put back'
find sd -type d -empty -delete
diff -r before sd
echo "ok: nothing changed"

rm -rf sd/*
mkdir -p sd/kaihen/bin/hen sd/kaihen/plugins sd/switch
reset
rm release/*
cp "$official" release/kaiHEN-1.0.2.zip
expect "refuses another release's version" 'not a kaiHEN release'
unchanged
python3 - <<'EOF'
import zipfile
with zipfile.ZipFile("release/kaiHEN-1.0.2.zip", "w") as b:
    b.writestr("sdcard/kaihen/../../../../escaped", "x")
EOF
expect "refuses a path outside the SD card" 'could not be unpacked'
[ ! -e escaped ] && [ ! -e ../escaped ] && [ ! -e sd/escaped ]
unchanged
rm release/*
expect "reports a server error" 'error 404'
unchanged
fi

if [ "$part" != general ]; then
# The official 1.0.0, whose zip has another name.
fresh() {
    rm -rf sd/* release/*
    mkdir -p sd/kaihen/bin/hen sd/kaihen/plugins sd/switch/ounceshell
    reset
    echo '{"version": "20261201.1"}' > sd/kaihen/system.json
    echo mine > sd/switch/ounceshell/ounceshell.nro
    echo mine > sd/switch/ounceshell/settings.txt
}
apps_installed() {
    cmp current/sdcard/switch/hpak.nro sd/switch/hpak.nro
    cmp current/sdcard/switch/ounceshell/ounceshell.nro sd/switch/ounceshell/ounceshell.nro
    cmp current/sdcard/hbmenu.nro sd/hbmenu.nro
    [ "$(cat sd/switch/ounceshell/settings.txt)" = mine ]
}
mkdir current
(cd current && unzip -q "$current")
fresh
cp "$current" release/kaihen_1_0_0.zip
expect "installs the official 1.0.0" 'result 3 version 1.0.0 locked 1 error "" apps ""'
[ ! -e sd/switch/hpak.nro ]
[ "$(cat sd/hbmenu.nro)" = mine ]
cmp current/sdcard/kaihen/bin/creport/rtld sd/kaihen/bin/creport/rtld
cmp current/sdcard/kaihen/system.json sd/kaihen/system.json
expect "1.0.0 is up to date afterwards" 'result 1 version 1.0.0'
echo damaged > sd/kaihen/bin/ro/main
result=$(./test again http://127.0.0.1:18099 | tail -1)
check "installs the latest release again" 'result 3 version 1.0.0 locked 1 error "" apps ""'
cmp current/sdcard/kaihen/bin/ro/main sd/kaihen/bin/ro/main
expect_apps "installs only the apps" 'result 3 version 1.0.0 locked 1 error "" apps "hbmenu, hpak, ounceshell"'
apps_installed
fresh
cp "$current" release/kaihen_1_0_0.zip
expect_with_apps "installs 1.0.0 with its apps" 'result 3 version 1.0.0 locked 1 error "" apps "hbmenu, hpak, ounceshell"'
apps_installed
cp "$official" "sd/a.zip"
cp "$current" "sd/b.zip"
result=$(./test list | grep '^\[' | xargs -d '\n' echo)
check "lists both official releases" "[b.zip] 1.0.0 latest installed apps [a.zip] 20261201.1 older apps"
rm sd/b.zip
result=$(./test list | grep '^\[')
check "never calls a version with a date the latest" "[a.zip] 20261201.1 older apps"
expect_zip "goes back to 20261201.1" a.zip keep 'result 3 version 20261201.1 locked 1 error ""'
[ "$(./test version)" = 20261201.1 ]
fresh
cp "$current" sd/b.zip
result=$(./test zip b.zip apps | tail -1)
check "installs a zip with its apps" 'result 3 version 1.0.0 locked 1 error "" apps "hbmenu, hpak, ounceshell"'
apps_installed
fresh
python3 - "$current" <<'EOF'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as a, zipfile.ZipFile("release/kaihen_1_0_0.zip", "w") as b:
    for e in a.infolist():
        if not e.filename.endswith(".nro"): b.writestr(e, a.read(e))
EOF
expect_apps "says when there are no apps" 'The release has no apps.'
fi
echo "All tests passed."
