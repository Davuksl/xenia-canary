@echo off
set VULKAN_SDK=C:\VulkanSDK\1.4.363.1
set PATH=%VULKAN_SDK%\Bin;%PATH%

rmdir /s /q build 2>nul

python xenia-build.py build --config release --cmake-define XENIA_GPU_VULKAN=ON --cmake-define XENIA_UI_VULKAN=OFF --cmake-define VULKAN_SDK="C:/VulkanSDK/1.4.363.1"