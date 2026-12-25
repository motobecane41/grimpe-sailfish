Name:       grimpe
Summary:    Two-button tower climber
Version:    1.0
Release:    2
License:    GPLv3+
Source0:    %{name}-%{version}.tar.bz2
BuildRequires:  pkgconfig(sdl2)
BuildRequires:  desktop-file-utils

%description
Grimpe: a tower climber in the spirit of Nebulus, played with two buttons:
hold the left or right half of the screen to turn the tower, touch both to
jump one floor up. Patrolling enemies, stars, extra lives, synthesized
sounds.

%prep
%setup -q -n %{name}-%{version}

%build
make clean
make %{?_smp_mflags} CFLAGS="%{optflags}"

%install
install -D -m 755 grimpe %{buildroot}%{_bindir}/grimpe
install -D -m 644 grimpe.desktop %{buildroot}%{_datadir}/applications/grimpe.desktop
for s in 86 108 128 172; do
  install -D -m 644 icons/${s}x${s}/grimpe.png \
    %{buildroot}%{_datadir}/icons/hicolor/${s}x${s}/apps/grimpe.png
done
desktop-file-install --delete-original \
  --dir %{buildroot}%{_datadir}/applications \
  %{buildroot}%{_datadir}/applications/*.desktop

%files
%defattr(-,root,root,-)
%{_bindir}/grimpe
%{_datadir}/applications/grimpe.desktop
%{_datadir}/icons/hicolor/*/apps/grimpe.png
