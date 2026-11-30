@echo off
rem Portable Windows package: blueMSX+ Win32 and QblueMSX/ImGui/SDL with
rem every machine's ROMs (romfill), an empty config folder and the VC++ runtime.
set E=%USERPROFILE%\Desarrollo\bmsx-export
set B=%USERPROFILE%\Desarrollo\blueMSX-plus
set R=%USERPROFILE%\Desarrollo\romfill\Machines
set Q=%E%\QblueMSX y ImGui
if exist "%E%" rmdir /s /q "%E%"
robocopy "%USERPROFILE%\Desarrollo\bmsx-run" "%E%\blueMSX+ Win32" /E /NFL /NDL /NJH /NJS /XF Gradius2.rom bluemsx.ini bluemsx_history.ini debugger.ini /XD SRAM >nul
mkdir "%E%\blueMSX+ Win32\SRAM"
rem The Win32 build powers the MSX on at launch only with this.
(echo autostart=1)> "%E%\blueMSX+ Win32\blueMSX.cfg"
robocopy "%R%" "%E%\blueMSX+ Win32\Machines" /E /NFL /NDL /NJH /NJS >nul
robocopy "%B%\build-win\bin" "%Q%\bin" /E /NFL /NDL /NJH /NJS /XF *.pdb *.ilk >nul
robocopy "%B%\build-win\share" "%Q%\share" /E /NFL /NDL /NJH /NJS /XD "MSX2 - NMS-8250 512K test" "MSX2 - NMS-8250 MIDI test" >nul
robocopy "%R%" "%Q%\share\bluemsx\Machines" /E /NFL /NDL /NJH /NJS >nul
mkdir "%Q%\config"
for /d %%V in ("C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Redist\MSVC\14.*") do set CRT=%%V\x64\Microsoft.VC143.CRT
copy /y "%CRT%\msvcp140*.dll" "%Q%\bin" >nul
copy /y "%CRT%\vcruntime140*.dll" "%Q%\bin" >nul
cd /d "%E%" && tar -czf ..\bmsx-export.tgz *
echo rc=%errorlevel%
