@echo off
rem Runs one command inside the QNX SDP 8.0 environment (Windows host path, chosen in Phase 0).
rem Usage: scripts\qnx.cmd qcc -V
call "%USERPROFILE%\qnx800\qnxsdp-env.bat" >nul
%*
