#!/bin/sh
# Build a binary RPM package for the distribution this runs on (Fedora, RHEL 10
# compatible) with a snapshot version, e.g. 0.90.1^20260914.144712.gff27a37
# ("^" sorts after 0.90.1, but before any later release). Same scheme as in
# make_deb.sh: UTC commit time, or the build time and ".dirty" if tracked files
# have uncommitted changes.
#
# Release builds: if HEAD carries the tag v<version> (version from
# configure.ac, e.g. v0.90) and the tree is clean, the package gets the plain
# version.
#
# Needs git and rpm-build, and the build dependencies:
#   sudo dnf builddep rpm/mhuxd.spec
# (dnf-plugins-core and the CRB repository on RHEL compatible distributions).
#
# Builds in a temporary directory from the files known to git. The package
# lands in the parent directory of the source tree.

set -e
cd "$(dirname "$0")"

release=$(sed -n 's/^AC_INIT(\[[^]]*\], *\[\([^]]*\)\].*/\1/p' configure.ac)
if [ -z "$release" ]; then
	echo "Can't find version in configure.ac" >&2
	exit 1
fi
version=$(echo "$release" | sed -E 's/(alpha|beta|rc)/~\1/')

rev=$(git rev-parse --short HEAD)
tree=HEAD
if ! git diff --quiet HEAD --; then
	# A commit object with the uncommitted changes, touches neither the
	# working tree nor the stash list.
	tree=$(git stash create)
	version=$version^$(date -u +%Y%m%d.%H%M%S).g$rev.dirty
elif [ "$(git rev-parse HEAD)" != "$(git rev-parse -q --verify "refs/tags/v$release^{commit}")" ]; then
	version=$version^$(TZ=UTC0 git log -1 --date=format-local:%Y%m%d.%H%M%S --format=%cd).g$rev
fi

top=$(mktemp -d)
trap 'rm -rf "$top"' EXIT
mkdir "$top/SOURCES"
git archive --prefix="mhuxd-$version/" -o "$top/SOURCES/mhuxd-$version.tar.gz" "$tree"
{
	sed "s/^Version:.*/Version:        $version/" rpm/mhuxd.spec
	echo
	echo "%changelog"
	echo "* $(LC_ALL=C TZ=UTC0 git log -1 --date=format-local:'%a %b %d %Y' --format=%cd) Matthias Moeller <dj5qv@maxec.de> - $version-1"
	echo "- See the file CHANGES in the source tree"
} > "$top/mhuxd.spec"

echo "Building RPM package, version $version"
rpmbuild -bb --define "_topdir $top" "$top/mhuxd.spec"
for f in "$top"/RPMS/*/mhuxd-"$version"-*.rpm; do
	cp "$f" ..
	ls -1 "../$(basename "$f")"
done
