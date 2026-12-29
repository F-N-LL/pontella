#!/bin/bash
# After changing strings: 1) run this, 2) translate anything marked "unfinished" in pontella_es.ts, 3) run it again. Needs qt6-tools.
# The .qm is kept in the repository so building needs no extra tools.
set -e; cd "$(dirname "$0")"
Q=${QT_TOOLS:-$(command -v qtpaths6 >/dev/null && qtpaths6 --query QT_INSTALL_BINS || echo /usr/lib/qt6/bin)}
"$Q/lupdate" ../src -no-obsolete -locations none -source-language en_US -target-language es -ts pontella_es.ts
"$Q/lrelease" pontella_es.ts -qm pontella_es.qm
if grep -q 'type="unfinished"' pontella_es.ts; then echo "Untranslated strings remain."; exit 1; fi
