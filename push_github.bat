@echo off
setlocal

set "REPO_DIR=%~dp0"
set "REMOTE_URL=https://github.com/sewn-404/PyBridgeMod.git"
set "BRANCH=main"
set "MSG=%~1"
if "%MSG%"=="" set "MSG=Update PyBridgeMod files"

pushd "%REPO_DIR%" || exit /b 1

where git >nul 2>nul
if errorlevel 1 (
    echo git not found in PATH.
    goto :fail
)

if not exist ".git" (
    git init -b "%BRANCH%" || goto :fail
    git remote add origin "%REMOTE_URL%" || goto :fail
) else (
    git remote get-url origin >nul 2>nul
    if errorlevel 1 (
        git remote add origin "%REMOTE_URL%" || goto :fail
    ) else (
        git remote set-url origin "%REMOTE_URL%" || goto :fail
    )
)

git add -A || goto :fail

git diff --cached --quiet
if errorlevel 1 (
    git commit -m "%MSG%" || goto :fail
) else (
    echo No changes to commit.
)

git branch -M "%BRANCH%" || goto :fail
git fetch origin "%BRANCH%" || goto :fail
git push --force-with-lease -u origin "%BRANCH%" || goto :fail

echo Done! https://github.com/%REMOTE_URL:~19,-4%
popd
exit /b 0

:fail
echo.
echo GitHub update failed.
popd
exit /b 1