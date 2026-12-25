QT       += core gui widgets network sql

CONFIG   += c++11
TARGET    = RemoteDeskHub
TEMPLATE  = app
VERSION   = 1.0.3

DEFINES += QT_DEPRECATED_WARNINGS

SOURCES += \
    main.cpp \
    session.cpp \
    dataio.cpp \
    dataexportdialog.cpp \
    mainwindow.cpp \
    sessioneditor.cpp \
    launcher.cpp \
    terminalwidget.cpp \
    sshwidget.cpp \
    sshtunnel.cpp \
    vncwidget.cpp \
    rdpwidget.cpp

HEADERS += \
    cursorutil.h \
    session.h \
    dataio.h \
    dataexportdialog.h \
    mainwindow.h \
    sessioneditor.h \
    launcher.h \
    terminalwidget.h \
    sshwidget.h \
    sshtunnel.h \
    vncwidget.h \
    rdpwidget.h

RESOURCES += resources.qrc

# Protocol libraries
INCLUDEPATH += /usr/include/freerdp2 /usr/include/winpr2
LIBS += -lfreerdp2 -lwinpr2 -lvncclient -lssh -lssl -lcrypto -lvterm -lz -ldl

QMAKE_CXXFLAGS += -std=c++11
