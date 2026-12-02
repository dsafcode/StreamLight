TEMPLATE = app
TARGET = tst_multiscreen
QT = core testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
INCLUDEPATH += $$PWD/../../app
SOURCES += $$PWD/tst_multiscreen.cpp
HEADERS += \
    $$PWD/../../app/streaming/multiscreenoptions.h \
    $$PWD/../../app/streaming/workspaceplan.h \
    $$PWD/../../app/settings/gamepadidentity.h
