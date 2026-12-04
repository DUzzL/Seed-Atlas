# Console tests of the loot analysis (src/loot).
#
# Build in a directory outside the repository:
#   qmake6 <repo>/src/loot/tests/loottest.pro && make -j8
# Usage: see the comment at the top of loottest.cpp (./loottest without
# arguments prints it). No game data is part of the repository: every test
# takes the game files and the reference data as arguments.

QT       = core gui
CONFIG  += console c++17 release
CONFIG  -= app_bundle
TARGET   = loottest

# the flags of the app (seed-atlas.pro): no fused multiply-adds
QMAKE_CFLAGS            = -fwrapv -ffp-contract=off
QMAKE_CXXFLAGS          = $$QMAKE_CFLAGS -std=gnu++17
QMAKE_CFLAGS_RELEASE    = -O3
QMAKE_CXXFLAGS_RELEASE  = -O3

SRC     = $$PWD/../..
ENGINE  = $$PWD/../../../seedatlas-engine

INCLUDEPATH += $$ENGINE $$SRC

# the engine is compiled into this build directory
SOURCES += \
    $$ENGINE/noise.c \
    $$ENGINE/biomenoise.c \
    $$ENGINE/biomes.c \
    $$ENGINE/layers.c \
    $$ENGINE/generator.c \
    $$ENGINE/finders.c \
    $$ENGINE/quadbase.c \
    $$ENGINE/strongholds.c \
    $$ENGINE/util.c

# the datapack generator: exact terrain heights for the structures that
# follow the terrain (villages)
include($$SRC/datapack/datapack.pri)
include($$PWD/../loot.pri)

SOURCES += loottest.cpp
