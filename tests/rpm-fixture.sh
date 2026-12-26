#!/usr/bin/env bash
# Build a noarch RPM without installing anything. The package is served only to the Fedora guest.
set -euo pipefail
[[ $# == 1 && -f $1/timer && ! -e $1/rpm ]] || { echo 'usage: rpm-fixture.sh GUEST_INPUTS' >&2; exit 2; }
inputs=$(realpath -- "$1")
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
export HOME=$work
mkdir -p "$work/SOURCES"
cp "$inputs/timer" "$work/SOURCES/timer"
cat >"$work/timer.spec" <<'SPEC'
Name: sl-ci-timer
Version: 1.0
Release: 1
Summary: Offline matrix timer
License: MIT
BuildArch: noarch
Source0: timer
AutoReqProv: no
%description
Test the native package transaction in an isolated guest.
%install
install -Dm755 %{SOURCE0} %{buildroot}/usr/bin/sl-ci-timer
%files
/usr/bin/sl-ci-timer
SPEC
rpmbuild --define "_topdir $work" -bb "$work/timer.spec"
python3 -B - "$inputs/rpm" "$work/RPMS/noarch/sl-ci-timer-1.0-1.noarch.rpm" <<'PY'
import sys
from createrepo_c import RepositoryWriter
with RepositoryWriter(sys.argv[1], num_packages=1) as repo:
    repo.add_pkg_from_file(sys.argv[2])
PY
