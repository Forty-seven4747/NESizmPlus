@echo off
set FXCGSDK=E:\Desktop\cpprizm\sdk
set PATH=%FXCGSDK%\bin;%PATH%
make.exe CONFIG=DeviceRelease clean
