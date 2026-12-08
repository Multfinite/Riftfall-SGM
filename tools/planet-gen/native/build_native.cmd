@echo off
setlocal EnableExtensions

REM Reproducible build for planetgen_kernels.dll (MSVC, Windows x64).
REM Output: tools\planet-gen\native\bin\planetgen_kernels.dll

set "SCRIPT_DIR=%~dp0"
set "SRC=%SCRIPT_DIR%"
set "OUT=%SCRIPT_DIR%bin"
if not exist "%OUT%" mkdir "%OUT%"

REM Try vcvars64 first (standard VS developer environment).
set "VCVARS="
if exist "W:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat" (
  set "VCVARS=W:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat"
)
if not defined VCVARS (
  for /f "usebackq delims=" %%V in (`where /R "%ProgramFiles(x86)%\Microsoft Visual Studio" vcvars64.bat 2^>nul`) do (
    if not defined VCVARS set "VCVARS=%%V"
  )
)

if defined VCVARS (
  call "%VCVARS%" >nul 2>&1
)

REM Fallback: direct cl.exe path (VS2019 Community, known location).
where cl >nul 2>&1
if errorlevel 1 (
  set "MSVC=W:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Tools\MSVC\14.29.30133"
  if exist "%MSVC%\bin\Hostx64\x64\cl.exe" (
    set "PATH=%MSVC%\bin\Hostx64\x64;%PATH%"
    set "INCLUDE=%MSVC%\include;%INCLUDE%"
    set "LIB=%MSVC%\lib\x64;%LIB%"
  )
)

where cl >nul 2>&1
if errorlevel 1 (
  echo ERROR: cl.exe not found. Install VS2019+ C++ tools or run from a VS Developer Command Prompt.
  exit /b 1
)

pushd "%OUT%"
del /q *.obj 2>nul

REM Compile common sources (scalar + OpenMP). /O2 /EHsc /openmp.
cl /nologo /std:c++17 /O2 /EHsc /openmp /c /DPLANETGEN_KERNELS_EXPORTS /I"%SRC%include" "%SRC%src\kernels.cpp" "%SRC%src\point_in_polygon.cpp" "%SRC%src\moisture.cpp" "%SRC%src\ocean.cpp"
if errorlevel 1 (
  set "RC=%ERRORLEVEL%"
  popd
  echo ERROR: build failed (common sources, rc=%RC%)
  exit /b %RC%
)

REM Compile AVX2 translation unit separately (runtime-dispatched from scalar code).
cl /nologo /std:c++17 /O2 /EHsc /openmp /arch:AVX2 /c /DPLANETGEN_KERNELS_EXPORTS /I"%SRC%include" /Fo:moisture_avx2.obj "%SRC%src\moisture_avx2.cpp"
if errorlevel 1 (
  set "RC=%ERRORLEVEL%"
  popd
  echo ERROR: build failed (avx2 source, rc=%RC%)
  exit /b %RC%
)

link /nologo /DLL /OUT:planetgen_kernels.dll kernels.obj point_in_polygon.obj moisture.obj ocean.obj moisture_avx2.obj
set "RC=%ERRORLEVEL%"
popd

if not "%RC%"=="0" (
  echo ERROR: link failed (rc=%RC%)
  exit /b %RC%
)

echo OK: %OUT%\planetgen_kernels.dll
exit /b 0
