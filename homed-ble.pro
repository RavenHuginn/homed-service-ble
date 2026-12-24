include(../homed-common/homed-common.pri)
include(../homed-common/homed-endpoint.pri)
include(../homed-common/homed-parser.pri)

HEADERS += \
    adapter.h \
    ble.h \
    controller.h \
    device.h \
    devices/bthome.h \
    devices/miscale.h \
    devices/mclh09.h

SOURCES += \
    adapter.cpp \
    ble.cpp \
    controller.cpp \
    device.cpp \
    devices/bthome.cpp \
    devices/miscale.cpp \
    devices/mclh09.cpp

QT += dbus
