# songyuan userland

This branch directly integrates SHNGROOT v2 OS/SystemOS mount windows, read-only cryptex handling, RAM boot/helper with optional persistent Data, and the verified Keychains UID64 ownership fix. These changes were previously maintained as parent-workspace patches; do not apply the same series again to this revision.

The FocalTech driver sends the standard annibale input protocol consumed by input26-service; no incompatible Redwood device name or event structure is used. tools/songyuan/add-touch-firmware.py adds the hash-checked stock PRAM to a copy of the RAM helper. It never reads a device or writes persistent Data. Firmware binaries are private inputs and are not in this repository. The kernel and payload must both explicitly opt in; successful packing does not prove touch works.

The deployment layout was changed by explicit user request on 2026-12-13: darwin is a 16GiB SHNGROOT system partition, darwin_var is a separate 32GiB APFS Data partition, and darwin_nvram reserves 32MiB. The old unixnu partition has been removed. OS/SystemOS remain read-only; init uses the existing root_os/root_systemos and darwin_var aliases, so mount semantics do not depend on the old physical tail offset. Never run a generic K90 partition installer against this already partitioned device. Current Setup scene and APFS runtime validation limitations are tracked by the parent hakios-songyuan workspace.

## 2026-12-14 Wallpaper / PosterBoard / Native Metal Progress

1. **ExtensionKit UI Running Extension Seeding (`userland/src/inject/inject_posterboard.c`)**:
   - Added `pb26_seed_ui_running_extension()` to instantiate `ExtensionKit._EXRunningUIExtension` into `ExtensionFoundation._EXRunningExtension.sharedInstance` for `*Poster*` extensions (`!= PosterBoard`), eliminating `Could not cast ... to ExtensionKit._EXRunningUIExtension` aborts.
   - Added `WeatherPoster`, `CollectionsPoster`, `UnityPoster`, and `AegirPoster` alongside `MercuryPosterExtension`, `GradientPosterExtension`, `EmojiPosterExtension`, `PridePosterExtension`, `KaleidoscopePoster`, and `PhotosPosterProvider` in `inject.conf` so unwhitelisted extensions do not abort on launch.
2. **PosterBoard Gallery Whitelist & Initial Poster Fallback (`userland/src/inject/inject_posterboard.c`)**:
   - Fixed `PBFBasicPosterGalleryLayoutProvider` lazy hooking (`pb26_install_basic_layout_hooks()`) inside `pb26_hook_gallery_init()` (supporting `handlePosterDescriptorsDidChange:withCompletion:` and `setPosterDescriptorsByExtensionBundleIdentifier:`), resolving `bl=0` where gallery whitelist filtering previously did not activate.
   - Ported `PBFInitialPosterHelper` fallback (`GradientPosterExtension:hero` / `MercuryPoster:fluidity.one`) and allowed `com.apple.runningboard.extensionkit` in `runningboardd` / `SecTask` / `xpc` entitlement hooks.
3. **Pure Native Metal Diagnostics (`userland/src/inject/sb_metal_experiment.m`, `inject_posterboard.c`)**:
   - Updated `sb_metal_experiment.m` to recognize `NativeBridgeMetalDevice` / `NativeAdrenoMetalDevice` (replacing the removed `libannibaleair.dylib` / `AnnibaleMetalDevice` check) and log to `kern.annibale.say`.
   - Verified on device: `MercuryPosterExtension` successfully obtains `NativeBridgeMetalDevice (Adreno (TM) 840 (raytracing disabled))` (`apple3=1`, `registration device=1`).
4. **Remaining Blocker at Pause**:
   - `MercuryPosterExtension` still stalls in `process-launch` for 20s and is terminated by `SpringBoard` Watchdog (`0x8BADF00D`), leaving lockscreen/gallery previews blank (`PosterUIFoundation.errorDomain 8: timeout hit` / `Poster scene is not ready: no content`).
   - A 4s/10s main-thread stack sampler (`pb26_mercury_sampler`) has been added to `install_mercury()` in `inject_posterboard.c` (verified compiling + passing `test-sb-metal-inject.py`), ready for the next boot if HakiOS work resumes.
