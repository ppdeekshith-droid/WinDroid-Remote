param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Debug'
)
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    # MSBuild's .NET Framework environment dictionary rejects PATH/Path duplicates.
    $buildPath = $env:PATH
    Remove-Item Env:PATH
    $env:Path = $buildPath
    cmake -S . -B out/vs2022 -G 'Visual Studio 17 2022' -A x64 -DCMAKE_PREFIX_PATH=C:/Qt/6.8.0/msvc2022_64 -DWD_BUILD_HOST=ON -DWD_BUILD_TESTS=ON
    if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed' }
    cmake --build out/vs2022 --config $Configuration --parallel 4
    if ($LASTEXITCODE -ne 0) { throw 'Native build failed' }
    ctest --test-dir out/vs2022 -C $Configuration --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw 'Native tests failed' }
} finally {
    Pop-Location
}
