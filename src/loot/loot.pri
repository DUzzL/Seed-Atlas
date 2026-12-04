# Loot of structure chests (namespace loot). Include this file from a qmake
# project; it needs Qt Core and Gui (QImage), the engine headers
# (seedatlas-engine) and src/ on the include path, and the zip reader of the
# datapack module (src/datapack/dpzip.cpp).

HEADERS += \
    $$PWD/loot.h \
    $$PWD/lootinternal.h \
    $$PWD/lootsearch.h \
    $$PWD/lootworld.h

SOURCES += \
    $$PWD/lootdata.cpp \
    $$PWD/lootgen.cpp \
    $$PWD/lootitems.cpp \
    $$PWD/lootjigsaw.cpp \
    $$PWD/lootmansion.cpp \
    $$PWD/lootmineshaft.cpp \
    $$PWD/lootnbt.cpp \
    $$PWD/lootsearch.cpp \
    $$PWD/lootstructures.cpp
