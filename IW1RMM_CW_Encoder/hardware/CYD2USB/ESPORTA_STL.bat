@echo off
setlocal
pushd "%~dp0" || exit /b 1
if not exist "stl" mkdir "stl"
set "SCAD=openscad.com"
if exist "%ProgramFiles%\OpenSCAD\openscad.com" set "SCAD=%ProgramFiles%\OpenSCAD\openscad.com"
"%SCAD%" -D "parte=\"frontale\"" -o "stl\Case-Front_Panel-CYD2USB.stl" "Case-CYD2USB.scad" || goto :errore
"%SCAD%" -D "parte=\"retro\"" -o "stl\Case-Rear_Panel-CYD2USB.stl" "Case-CYD2USB.scad" || goto :errore
echo Esportazione completata.
popd
exit /b 0
:errore
echo Esportazione fallita. Verificare che OpenSCAD sia installato.
popd
exit /b 1
