with open(r'C:\xenianet\xenia-canary-netplay.config.toml', 'r') as f:
    content = f.read()

old = """xenos_sample_positions = false                    	# Rasterize 2x and 4x MSAA render targets at the Xenos sample positions, like real hardware, if the GPU and driver support it.
                                                   	# Only applies to RTV/FBO - ROV/FSI render targets always use Xenos positions since they safely map coverage and calculate depth in-shader.


[GPU.Debug]"""

new = """xenos_sample_positions = false                    	# Rasterize 2x and 4x MSAA render targets at the Xenos sample positions, like real hardware, if the GPU and driver support it.
                                                   	# Only applies to RTV/FBO - ROV/FSI render targets always use Xenos positions since they safely map coverage and calculate depth in-shader.
vulkan_device = 0                                 	# Force discrete GPU (Radeon RX 570) - 0=RX570, 1=integrated


[GPU.Debug]"""

if old in content:
    content = content.replace(old, new)
    with open(r'C:\xenianet\xenia-canary-netplay.config.toml', 'w') as f:
        f.write(content)
    print('Done')
else:
    print('Not found')
    idx = content.find('xenos_sample_positions = false')
    if idx >= 0:
        print(repr(content[idx:idx+500]))