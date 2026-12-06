@echo off
rem Exercises arguments, goto and exit handling.
echo Script : %0
echo Arg 1  : [%1]
echo Arg 2  : [%2]
echo Arg *  : [%*]
echo.
echo Goto test:
goto skip
echo THIS LINE MUST NOT APPEAR
:skip
echo goto jumped over the hidden line
echo.
echo Exit test:
exit /b
echo THIS LINE MUST NOT APPEAR EITHER
