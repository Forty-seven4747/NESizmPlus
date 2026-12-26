@echo off
set FXCGSDK=E:\Desktop\cpprizm\sdk
set PATH=%FXCGSDK%\bin;%PATH%
make.exe DEFINES="-DTARGET_PRIZM=1 -DDEBUG=0" UTILS_INC="-I%FXCGSDK%\include" CONFIG=DeviceRelease
