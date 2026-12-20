@echo off
rem SPDX-License-Identifier: MIT
setlocal EnableExtensions
cd /d "%~dp0.."

where cmake >nul 2>nul
if errorlevel 1 (echo [PCBuild] cmake was not found in PATH & exit /b 1)

set "GENERATOR=Visual Studio 18 2026"
if defined CMAKE_GENERATOR set "GENERATOR=%CMAKE_GENERATOR%"
set "BUILD_DIR=build"

if not exist "%BUILD_DIR%\CMakeCache.txt" (
  echo [PCBuild] Configuring CMake in %BUILD_DIR% ...
  cmake -S . -B "%BUILD_DIR%" -G "%GENERATOR%" -A x64 -DBUILD_TESTING=OFF
  if errorlevel 1 goto :fail
)

echo [PCBuild] Building cardkit-host (Release) ...
cmake --build "%BUILD_DIR%" --config Release --target cardkit-host -- /m
if errorlevel 1 goto :fail

if not exist "dist" mkdir "dist"
copy /Y "%BUILD_DIR%\host\Release\cardkit-host.exe" "dist\cardkit-host.exe" >nul
if errorlevel 1 goto :fail

echo [PCBuild] OK: dist\cardkit-host.exe
exit /b 0

:fail
echo [PCBuild] Build failed.
exit /b 1
