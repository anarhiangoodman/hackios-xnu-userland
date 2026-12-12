# songyuan userland

This branch directly integrates SHNGROOT v2 OS/SystemOS mount windows, read-only cryptex handling, RAM boot/helper with optional persistent Data, and the verified Keychains UID64 ownership fix. These changes were previously maintained as parent-workspace patches; do not apply the same series again to this revision.

The FocalTech driver sends the standard annibale input protocol consumed by input26-service; no incompatible Redwood device name or event structure is used. tools/songyuan/add-touch-firmware.py adds the hash-checked stock PRAM to a copy of the RAM helper. It never reads a device or writes persistent Data. Firmware binaries are private inputs and are not in this repository. The kernel and payload must both explicitly opt in; successful packing does not prove touch works.

The deployment layout retains the existing 32GiB unixnu SHNGROOT partition with OS/SystemOS read-only and a separate 16GiB writable Data window at offset 16GiB. Never run a generic K90 partition installer against this device. Current Setup scene and APFS runtime validation limitations are tracked by the parent hakios-songyuan workspace.
