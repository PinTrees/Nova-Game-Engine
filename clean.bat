@echo off
rem NOVA Game Engine - remove regenerable build / test outputs to free disk space.
rem Keeps Binaries\TextureCache, ShaderCache, VirtualTextureCache (slow to rebuild) - delete those by hand if needed.
rem After this, run build.bat (CMake configure + build) before using the editor again.
setlocal
cd /d "%~dp0"
echo ===================================================
echo   NOVA Game Engine - Cache ^& Disk Cleanup Tool
echo ===================================================

echo [1/3] Build and test output folders...
for %%D in ("build" "TestResults" "Android\build" "Web\build" "Web\Host\obj" "Web\Host\bin" "Intermediate") do (
    if exist %%D (
        rmdir /s /q %%D
        echo   - Removed %%~D\
    )
)

echo [2/3] Binaries left behind by a locked rebuild (*.locked*)...
del /q /f "Binaries\*.locked*" >nul 2>&1

echo [3/3] Temporary compiler outputs (*.pch, *.ilk)...
del /s /q /f *.pch >nul 2>&1
del /s /q /f *.ilk >nul 2>&1

echo ===================================================
echo   Cleanup Complete! Re-run build.bat to compile.
echo ===================================================
