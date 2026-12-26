@echo off
set FXCGSDK=E:\Desktop\cpprizm\sdk
set PATH=%FXCGSDK%\bin;%PATH%
make.exe DEFINES="-DTARGET_PRIZM=1 -DDEBUG=1" UTILS_INC="-I%FXCGSDK%\include" CONFIG=DeviceDebug
