# SPDX-License-Identifier: GPL-3.0-or-later
#
# The SDKs besides ESP-IDF, which only the SLZB-MR5U's build needs: HomeKit's and
# Matter's. tools/setup_sdks.sh installs exactly these, tools/build.sh refuses
# others. Before a change: what both keep in the flash has to stay readable, and
# the functions that components/nb_home puts others in front of have to be the same.

NB_HOMEKIT_COMMIT="613f0a755eccfe7f1ec8f0163e70f151484e5d9b"
NB_MATTER_BRANCH="release/v1.6.1"
NB_MATTER_COMMIT="3bf7aa53c212d5ef42b76515b202d35405ab3c1d"
# What Matter's build runs that isn't in ESP-IDF's Python.
NB_MATTER_PYTHON="lark==1.1.2 stringcase==1.2.0 jinja2==3.1.6 markupsafe==3.0.3"
