Name:       fracas
Summary:    Two-button brick breaker
Version:    1.0
Release:    2
License:    GPLv3+
Source0:    %{name}-%{version}.tar.bz2
BuildRequires:  pkgconfig(sdl2)
BuildRequires:  desktop-file-utils

%description
Fracas: a brick breaker played with two buttons, left and right halves of
the screen. Ten levels, bonuses, synthesized sounds.

%prep
%setup -q -n %{name}-%{version}

%build
make clean
make %{?_smp_mflags} CFLAGS="%{optflags}"

%install
install -D -m 755 fracas %{buildroot}%{_bindir}/fracas
install -D -m 644 fracas.desktop %{buildroot}%{_datadir}/applications/fracas.desktop
for s in 86 108 128 172; do
  install -D -m 644 icons/${s}x${s}/fracas.png \
    %{buildroot}%{_datadir}/icons/hicolor/${s}x${s}/apps/fracas.png
done
desktop-file-install --delete-original \
  --dir %{buildroot}%{_datadir}/applications \
  %{buildroot}%{_datadir}/applications/*.desktop

%files
%defattr(-,root,root,-)
%{_bindir}/fracas
%{_datadir}/applications/fracas.desktop
%{_datadir}/icons/hicolor/*/apps/fracas.png
