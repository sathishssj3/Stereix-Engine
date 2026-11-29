Hey r/flat2vr & r/virtualreality,

Over the past year, the flat-to-VR modding scene has exploded—tools like UEVR and standalone injectors have proven that the best VR experiences are often flat PC games given true depth. 

However, the barrier to entry is still brutal:
- Hunting down per-game profiles and config files.
- Spending 45 minutes fixing shadow depth peeling and broken HUD layers.
- Updates to the game completely breaking custom injectors.

We’re building **Stereix Engine** with one guiding principle: **ANY GAME IN VR. ONE CLICK.**

### How the Architecture Works
Instead of injecting game-specific camera hooks or requiring engine-level modding, Stereix operates at the graphics API runtime:
* **Universal Swapchain & Render Hooking**: Native hooks across **DirectX 11, DirectX 12, and Vulkan**.
* **Zero Per-Game Profiles**: Automatically analyzes swapchain depth buffers and projection matrices to synthesize stereoscopic views without per-game configuration files.
* **OpenXR Native Pipeline**: Direct delivery to SteamVR, Oculus/Quest Link, Virtual Desktop, and OpenXR runtimes with zero intermediate translation lag.

### The Performance Target: 11.1ms
VR comfort lives or dies by frame pacing. Stereix Engine is engineered around a hard **11.1ms frame budget (native 90 FPS)**:
* Asynchronous stereo reprojection handles eye-buffer delivery independently of game render ticks.
* AI-assisted stereo buffer reconstruction runs on an async DirectML/ONNX worker thread (<1.5ms overhead), preserving GPU cycles for the actual game.

### Next Steps & Closed Alpha
We’re currently testing injection across popular DX11/DX12 and Vulkan titles and will be opening up the first closed alpha batch to community testers next month.

If you’re interested in stress-testing your favorite flat games in VR, drop your most-wanted flat PC games below, or join the alpha waitlist on our Discord: **[Link to Discord]**
