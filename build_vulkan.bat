@echo off
set VULKAN_SDK=C:\VulkanSDK\1.4.363.1
set PATH=%VULKAN_SDK%\Bin;%PATH%
python xenia-build.py configure --cc msc
if errorlevel 1 exit /b 1
python xenia-build.py build --config release