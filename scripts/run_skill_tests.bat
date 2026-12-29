@echo off
chcp 65001 >nul
cd /D "%~dp0"

call run_vsdevcmd.bat -host_arch=x64 -arch=x86
if errorlevel 1 exit /b %errorlevel%

cd ..
if not exist "output\Tests" mkdir "output\Tests"

cl /nologo /std:c++20 /utf-8 /EHsc /W4 /Od /Zi ^
    /Fo"output\Tests\SkillLogicTests.obj" ^
    /Fd"output\Tests\SkillLogicTests.pdb" ^
    /Fe"output\Tests\SkillLogicTests.exe" ^
    "tests\SkillLogicTests.cpp"
if errorlevel 1 exit /b %errorlevel%

"output\Tests\SkillLogicTests.exe"
exit /b %errorlevel%
