QT += testlib
QT -= gui

CONFIG += qt
CONFIG += console
CONFIG += warn_on
CONFIG += depend_includepath
CONFIG += testcase
CONFIG += no_testcase_installs
CONFIG -= app_bundle

TEMPLATE = app

SOURCES += \
    main.cpp \
    test.c \
    test_ringsocket.cpp \
    test_duplexringbuffer.cpp \
    test_duplexringsocket.cpp

HEADERS += \
    test_ringsocket.h \
    test_duplexringbuffer.h \
    test_duplexringsocket.h \
    autotest.h \
    test.h

INCLUDEPATH += \
    ../shared

QMAKE_CFLAGS_DEBUG += -save-temps

include(../../qmake/common.pri)
include(../../qmake/libblight.pri)
include(../../qmake/libblight_protocol.pri)

target.path = $$TESTS_INSTALL_PATH
INSTALLS += target
