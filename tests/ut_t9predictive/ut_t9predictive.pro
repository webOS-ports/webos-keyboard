TARGET = ut_t9predictive
include(../tests.pri)

SOURCES += \
    ut_t9predictive.cpp \
    $$PWD/../../src/plugin/t9predictive.cpp \
    $$PWD/../../src/plugin/t9multitap.cpp \
    $$PWD/../../src/plugin/t9layouts_generated.cpp

HEADERS += \
    $$PWD/../../src/plugin/t9predictive.h \
    $$PWD/../../src/plugin/t9multitap.h
