#!/bin/bash
# After changing strings: 1) run this, 2) translate anything marked "unfinished" in pontella_en.ts, 3) run it again. Needs qt6-tools.
# The .qm is kept in the repository so building needs no extra tools.
set -e; cd "$(dirname "$0")"
Q=${QT_TOOLS:-$(command -v qtpaths6 >/dev/null && qtpaths6 --query QT_INSTALL_BINS || echo /usr/lib/qt6/bin)}
"$Q/lupdate" ../src -no-obsolete -locations none -source-language es -target-language en_US -ts pontella_en.ts
"$Q/lrelease" pontella_en.ts -qm pontella_en.qm
if grep -q 'type="unfinished"' pontella_en.ts; then echo "Untranslated strings remain."; exit 1; fi
