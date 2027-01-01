TARGET = ut_correction
include(../tests.pri)

INCLUDEPATH += $$PWD/../../src/lib/logic

SOURCES += \
    ut_correction.cpp \
    $$PWD/../../src/lib/logic/correction.cpp \
    $$PWD/../../src/lib/logic/correctiondata.cpp \
    $$PWD/../../src/lib/logic/wordcounts.cpp

LIBS += -lsqlite3

HEADERS += $$PWD/../../src/lib/logic/correction.h
