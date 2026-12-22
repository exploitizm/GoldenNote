# GoldenNote - Package the native game with RPM's ELF dependency discovery.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
Name: goldennote
Version: %{game_version}
Release: 1%{?dist}
Summary: Karaoke game with live pitch scoring
License: GPL-3.0-or-later
Requires: ca-certificates

%description
Sing along to UltraStar charts using microphones or phones.

%install
mkdir -p "%{buildroot}"
cp -a "%{_topdir}/stage/usr" "%{buildroot}/"

%files
/usr/bin/goldennote
/usr/lib/goldennote
/usr/share/goldennote
/usr/share/applications/goldennote.desktop
/usr/share/icons/hicolor/512x512/apps/goldennote.png
/usr/share/doc/goldennote
