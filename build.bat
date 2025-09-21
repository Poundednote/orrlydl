@echo off
set CommonCompilerFlags=/Fobuild\ /Febuild\ /Fdbuild\ -Zi -Od -W4 -wd4018 -wd4201 -w44062 /MD
mkdir "build"

cl %CommonCompilerFlags%  .\win32_main.cpp %Includes% %CommonLinkerFlags%

IF (%1 == "test") (
        cl %CommonCompilerFlags% ..\tests.cpp %CommonLinkerFlags%
)
