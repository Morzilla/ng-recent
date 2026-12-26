# SPDX-License-Identifier: CC0-1.0
%global commit      902967ce385a9370ec1fee5d53555619024efd31
%global shortcommit %(c=%{commit}; echo ${c:0:7})
%global snapdate    202612262329

Name:           ng-recent
Version:        0.1^%{snapdate}git%{shortcommit}
Release:        1%{?dist}
Summary:        What happened lately to files and folders, for KDE file views
License:        LGPL-2.1-or-later AND CC0-1.0
URL:            https://github.com/Morzilla/ng-recent
Source0:        %{url}/archive/%{commit}/ng-recent-%{shortcommit}.tar.gz

BuildRequires:  cmake
BuildRequires:  extra-cmake-modules
BuildRequires:  gcc-c++
BuildRequires:  kf6-rpm-macros
BuildRequires:  qt6-qtbase-devel
BuildRequires:  cmake(KF6KIO)
BuildRequires:  cmake(KF6StatusNotifierItem)
# what happened with every program closed, and which application did it
Suggests:       ng-fsevents

%description
KDE's "Recent Files" only knows the files an application opened. ng-recent
lists what happened lately to the files and folders of the user: created,
added, modified, downloaded, made by a quick action of Dolphin NG, opened.
It is a KIO worker (ngrecent:/) that needs nothing running. Dolphin NG and
Dialog NG show it in place of "Recent Files" when it is installed.

%prep
%autosetup -n ng-recent-%{commit}

%build
%cmake_kf6
%cmake_build

%install
%cmake_install

%files
%license LICENSES/LGPL-2.1-or-later.txt LICENSES/CC0-1.0.txt
%doc README.md
%{_bindir}/ng-recent-list
%{_bindir}/ng-recentd
%{_bindir}/ng-recent-status
%{_datadir}/dbus-1/services/org.ng.Recent1.service
%{_sysconfdir}/xdg/autostart/ng-recent-status.desktop
%{_datadir}/icons/hicolor/scalable/apps/ngfsevents*.svg
%{_kf6_plugindir}/kio/ngrecent.so

%changelog
* Sat Dec 26 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.1^202612262329git902967c-1
- The list is made in a fraction of the time, with the same result
- Folders left out are recognised by their real paths and through links too
- The journal is readable by its owner only from the start
- The tray icon tells truly which files a loss can hide

* Thu Dec 17 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.1^202612171521gitfb1b9a4-1
- Translations: a .po file per language in the programs; Russian
- The program that did something is given apart from the text

* Fri Dec 04 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.1^202612042259gitc1fd72d-1
- Options: the folders recorded all the same (ng-fsevents' always lists), counted as the file changes

* Wed Dec 02 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.1^202612021035git20377ee-1
- The tray icon stays hidden when ng-fsevents is not installed, and says how to install it

* Tue Dec 01 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.1^202612011013gitba62928-1
- Status: a service that is not installed is said so, not given a command to start it

* Mon Nov 30 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.1^202611301626git40503c8-1
- Files changed in one go are one line also without the ng-fsevents service

* Mon Nov 30 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.1^202611301343gitb0f47f1-1
- Options: an Info button, About in the tray menu

* Mon Nov 30 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.1^202611292309git3c50bbe-1
- Options: a tidier window with the state at a glance
- An icon of its own in the tray (a lens on a file), with a red or amber dot when something is wrong
- Review fixes: escaped journal lines are marked, the later of two actions

* Sun Nov 29 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.1^202611292235git7aa1c39-1
- Options: the exclusions file says what the system file already leaves out

* Sun Nov 29 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.1^202611292229gitfbb79fc-1
- Options: Record only these, the list of the only things the service records
- Names with tabs in the journal, exclusions for every source, the later of two actions, a scan that stops with its budget

* Sun Nov 29 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.1^202611292157git73f0bde-1
- Asks ng-fsevents, where installed: changes made with every program closed, and the application that made them
- Things done in one go are one entry that opens (ngrecent:/op/...); what was done by hand apart from what happened on its own
- ng-recentd, a session service for other programs (org.ng.Recent1), and an icon in the system tray with the state
- Opened files are left out unless asked for

* Fri Nov 27 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.1^202611262238git7638e8f-1
- First package
