# DesignCore：面试复盘文档《云盘项目核心设计与面试问答详解.md》主要技术点的代码对照与自测
# 独立的控制台验证程序，不修改也不依赖原 QtIM 的 Client/Server 工程。
# 构建（out-of-source，例如在 C:\Temp\designcore 下）：
#   qmake.exe D:\project\QT\DesignCore\DesignCore.pro
#   mingw32-make.exe -j4
#   set PATH=D:\app\QT\5.14.2\mingw73_64\bin;D:\app\QT\Tools\mingw730_64\bin;%PATH%
#   release\DesignCoreTests.exe

QT += core network sql
QT -= gui

TEMPLATE = app
TARGET = DesignCoreTests
CONFIG += console c++11
CONFIG -= app_bundle

INCLUDEPATH += $$PWD/src

HEADERS += \
    $$PWD/src/framecodec.h \
    $$PWD/src/security.h \
    $$PWD/src/proofservice.h \
    $$PWD/src/progress.h \
    $$PWD/src/scheduler.h \
    $$PWD/src/storage.h \
    $$PWD/src/uploadstatemachine.h \
    $$PWD/src/uploadcoordinator.h \
    $$PWD/src/repository.h

SOURCES += \
    $$PWD/src/framecodec.cpp \
    $$PWD/src/security.cpp \
    $$PWD/src/proofservice.cpp \
    $$PWD/src/progress.cpp \
    $$PWD/src/scheduler.cpp \
    $$PWD/src/storage.cpp \
    $$PWD/src/uploadstatemachine.cpp \
    $$PWD/src/uploadcoordinator.cpp \
    $$PWD/src/repository.cpp \
    $$PWD/tests/main.cpp

RESOURCES += $$PWD/resources.qrc