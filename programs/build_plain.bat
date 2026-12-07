@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 >nul
cd /d "%~dp0"
cl /nologo /std:c++20 /MT /O2 /W3 /guard:cf- /GS- /Fe:build\PLAIN.EXE /Fobuild\plain.obj plain.cpp kernel32.lib
