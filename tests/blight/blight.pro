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

# SegmentedRingBuffer is compiled into the test binary directly, so the tests
# exercise the real implementation without linking the display server.
SOURCES += \
    ../../applications/display-server/segmentedringbuffer.cpp \
    main.cpp \
    test_segmentedringbuffer.cpp

# The base implementation comes from libblight_protocol.pri below, which adds
# both the include path and the -lblight_protocol link, so ringbuffer.cpp is
# not compiled into this binary. Compiling it here too would duplicate the
# RingBufferBase symbols.

HEADERS += \
    ../../applications/display-server/segmentedringbuffer.h \
    test_segmentedringbuffer.h \
    autotest.h

INCLUDEPATH += \
    ../../applications/display-server \
    ../../shared

QMAKE_CFLAGS_DEBUG += -save-temps

include(../../qmake/common.pri)
include(../../qmake/libblight_protocol.pri)

target.path = $$TESTS_INSTALL_PATH
INSTALLS += target