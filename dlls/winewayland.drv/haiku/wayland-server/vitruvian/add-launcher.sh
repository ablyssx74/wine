#!/bin/sh
# Adds Wine Launcher and the Windows file types to a package's root folder, which already has DEBIAN/postinst:
#   sh add-launcher.sh <root>
# The types go into the system's type database, where every user finds them. A type is a file there whose attributes
# describe it, and a .deb carries no attributes: they are shipped as resources and copied by postinst.
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
app=/system/apps/WineLauncher
sig=application/x-vnd.Wine-Launcher

mkdir -p "$root/system/apps" "$root/system/lib/vos-wine/types"
# a Windows program marked executable is run by the kernel, not opened: it is told to start Wine
install -Dm755 "$here/binfmt-run" "$root/usr/lib/vos-wine/binfmt-run"
mkdir -p "$root/usr/lib/binfmt.d"
echo ':vosWine:M::MZ::/usr/lib/vos-wine/binfmt-run:' > "$root/usr/lib/binfmt.d/vos-wine.conf"
g++ -std=c++17 -O2 -s "$here/launcher.cpp" -o "$root$app" $(pkg-config --cflags --libs vos) -lbe
rc -o "$tmp/launcher.rsrc" "$here/launcher.rdef"
xres -o "$root$app" "$tmp/launcher.rsrc"

# type <name> <more resources>
type() {
	name=$1
	{
		echo "resource(1, \"META:TYPE\") \"application/$name\";"
		cat
	} > "$tmp/$name.rdef"
	rc -o "$root/system/lib/vos-wine/types/$name.rsrc" "$tmp/$name.rdef"
}
# windows <name> <description> <extension> <more resources>
windows() {
	{
		echo "resource(2, \"META:S:DESC\") #'MSDC' \"$2\";"
		echo "resource(3, \"META:PREF_APP\") #'MSIG' \"$sig\";"
		echo "resource(4, \"META:EXTENS\") message { \"extensions\" = \"$3\" };"
		printf '%s\n' "$4"
	} | type "$1"
}
windows x-dosexec "Windows program" exe ""
windows x-ms-installer "Windows installer" msi ""
# by content, which is looked at before the name: a shortcut's header, and what most batch files begin with (they are
# plain text otherwise)
windows x-ms-shortcut "Windows shortcut" lnk 'resource(5, "META:SNIFF_RULE") "0.80 (0x4c00000001140200)";'
windows x-ms-batch "Windows batch file" bat 'resource(5, "META:SNIFF_RULE") "0.50 (-i \"@echo off\")";'
# the launcher itself: where the registrar finds it by its signature (file names there are in lower case)
type x-vnd.wine-launcher <<END
resource(2, "META:PREF_APP") #'MSIG' "$sig";
resource(3, "META:PPATH") #'MPTH' "$app";
END

cat >> "$root/DEBIAN/postinst" <<'END'
resattr -O -o /system/apps/WineLauncher /system/apps/WineLauncher || true
db=/system/data/mime_db/application
mkdir -p $db
for f in /system/lib/vos-wine/types/*.rsrc; do
	t=$db/$(basename "$f" .rsrc)
	: > "$t" && resattr -O -o "$t" "$f" || true
done
systemctl restart systemd-binfmt 2>/dev/null || true
if [ "$1" = configure ]; then
	echo "vos-wine: restart the system so that double-clicking Windows files is recognised"
fi
END
cat > "$root/DEBIAN/postrm" <<'END'
#!/bin/sh
if [ "$1" = remove ] || [ "$1" = purge ]; then
	for t in x-dosexec x-ms-installer x-ms-shortcut x-ms-batch x-vnd.wine-launcher; do
		rm -f /system/data/mime_db/application/$t
	done
	systemctl restart systemd-binfmt 2>/dev/null || true
fi
END
chmod 755 "$root/DEBIAN/postrm"
