@echo off
rem git, except "describe" inside the Simpsons checkout fails (its v2026.11.26 tag breaks rexglue-sdk's version floor).
if /i "%~1"=="describe" (echo %CD% | findstr /i "recomp-refresh" >nul && exit /b 128)
"C:\Program Files\Git\cmd\git.exe" %*
