@echo off
rem Starts the local WebHorus copy and opens it in the browser. Ctrl+C stops it.
cd /d "%~dp0..\webhorus\web" || exit /b 1
if not exist src\dist\index.html call npx vite build || exit /b 1
npx vite preview --host 127.0.0.1 --port 4173 --strictPort --open %*
