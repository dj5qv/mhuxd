# RPM package for Fedora and RHEL 10 compatible distributions (AlmaLinux,
# Rocky Linux, CentOS Stream). Build it with ../make_rpm.sh, which makes the
# source tarball and sets the version (from configure.ac) and the changelog.

Name:           mhuxd
Version:        0
Release:        1%{?dist}
Summary:        Device router for microHAM keyers
License:        GPL-2.0-only
URL:            https://mhuxd.dj5qv.de
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  gcc
BuildRequires:  make
BuildRequires:  autoconf
BuildRequires:  automake
BuildRequires:  pkgconf-pkg-config
BuildRequires:  libev-devel
BuildRequires:  systemd-devel
BuildRequires:  systemd-rpm-macros
BuildRequires:  fuse-devel
BuildRequires:  jansson-devel

# setfacl in the udev rule, modprobe in the service
Requires:       acl
Requires:       kmod
# The cuse kernel module, needed for the virtual serial ports, isn't in the
# default kernel packages. Conditional, for systems with another kernel.
Requires:       (kernel-modules-extra if kernel-core)
%{?systemd_requires}
%if 0%{?rhel}
Requires(pre):  shadow-utils
%endif
# rigctld
Suggests:       hamlib

%description
mhuxd is a device router daemon for microHAM keyers. It provides virtual
serial ports and TCP ports for radio control, PTT, CW and FSK keying, and is
configured with a web browser at http://localhost:5052/.

%prep
%autosetup

%build
./autogen.sh
%configure --with-rundir=/run/mhuxd
%make_build

%install
%make_install
# Made by the service (RuntimeDirectory=)
rmdir %{buildroot}/run/mhuxd
# Packaged with %%license
rm %{buildroot}%{_docdir}/%{name}/COPYING

install -d %{buildroot}%{_unitdir}
# sbin is a symlink to bin since Fedora 42
sed 's|/usr/sbin/mhuxd|%{_sbindir}/mhuxd|' debian/mhuxd.service > %{buildroot}%{_unitdir}/mhuxd.service
chmod 644 %{buildroot}%{_unitdir}/mhuxd.service
install -Dpm 644 debian/mhuxd.udev %{buildroot}%{_udevrulesdir}/59-mhuxd.rules
install -Dpm 644 rpm/mhuxd.sysusers %{buildroot}%{_sysusersdir}/mhuxd.conf
install -Dpm 644 rpm/mhuxd.logrotate %{buildroot}%{_sysconfdir}/logrotate.d/mhuxd

%check
# Decoder tests only, the others in there depend on real time.
%make_build -C tests/cat cat_replay
(cd tests/cat && ./cat_replay traces/*.trace)

%if 0%{?rhel}
# On Fedora rpm creates the account from the sysusers file. The rpm of RHEL 10
# doesn't, and the directories below /var need it when they are unpacked.
%pre
getent group mhuxd >/dev/null || groupadd -r mhuxd
getent passwd mhuxd >/dev/null ||
    useradd -r -g mhuxd -d / -M -s /usr/sbin/nologin -c "mhuxd daemon" mhuxd
usermod -a -G dialout mhuxd
%endif

%post
%systemd_post mhuxd.service
# If /dev/cuse is already there, the udev rule has to be applied to it.
if [ -e /dev/cuse ] && [ -d /run/udev ]; then
    udevadm control --reload || :
    udevadm trigger --action=add /dev/cuse || :
fi

%preun
%systemd_preun mhuxd.service

%postun
%systemd_postun_with_restart mhuxd.service

%posttrans
# kernel-modules-extra may have been installed for a newer kernel than the
# running one.
if [ -d /run/systemd/system ] && ! modinfo cuse >/dev/null 2>&1; then
    echo "mhuxd: no cuse module for the running kernel $(uname -r), please reboot." >&2
fi
:

%files
%license COPYING
%doc %{_docdir}/%{name}
%{_sbindir}/mhuxd
%{_datadir}/%{name}
%{_mandir}/man8/mhuxd.8*
%{_unitdir}/mhuxd.service
%{_udevrulesdir}/59-mhuxd.rules
%{_sysusersdir}/mhuxd.conf
%config(noreplace) %{_sysconfdir}/logrotate.d/mhuxd
%dir %attr(0755,mhuxd,mhuxd) %{_localstatedir}/lib/mhuxd
%dir %attr(0755,mhuxd,mhuxd) %{_localstatedir}/log/mhuxd
