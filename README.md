# fanctl

Fan control for Apple Silicon Macs running Asahi Linux (tested on M1 Pro MacBook Pro 16", kernel 7.3.0-aurora).

## Why a kernel module?

On current Asahi/Aurora kernels, `macsmc_hwmon` exposes fan RPM readouts and `fanX_target` files, but writes are blocked because:

- the older `fan_control` module parameter no longer exists, and
- the newer `macsmc_hwmon_fans_request()` API is gated behind a device-tree property (`apple,fan-manual-control`) that this machine's DT lacks.

This module talks directly to the SMC using the exported `apple_smc_write()` kernel API — the same SMC keys (`F0Md`/`F0Tg`, `F1Md`/`F1Tg`) the in-tree driver uses for manual fan control.

## Safety

- `fanctl 0` (or `fanctl auto`, or unloading the module) returns both fans to automatic SMC control.
- Manual fan control is inherently unsafe: the SMC firmware will not protect against overheating from an overly quiet fan curve. Use with care.
- The kernel is tainted when this out-of-tree module is loaded.

## Install

```bash
make install
```

This builds and installs `fanctl.ko`, installs the `fanctl` CLI to `/usr/local/bin`, and loads the module. (`./install.sh` does the same thing.)

To load automatically at boot:

```bash
echo fanctl | sudo tee /etc/modules-load.d/fanctl.conf
```

## Makefile targets

```bash
make           # build fanctl.ko
make install   # build + install module and CLI, then load
make load      # load the module
make unload    # unload (returns fans to SMC)
make reload    # unload + load
make speed     # show current speed and live RPMs
make clean     # remove build artifacts
make help      # list these targets
```

## Usage

```bash
fanctl status        # current setting + live RPMs
fanctl set 60        # 60% fan speed
fanctl auto          # return to automatic SMC control
fanctl max           # 100%
```

> **Note:** `fancontrol` (no `ctl`) is a different program — the lm-sensors
> daemon, which errors with `Can't read configuration file` because
> `/etc/fancontrol` does not exist here. In this project folder there is a
> `./fancontrol` shim that forwards to `./fanctl`, so either command works
> when you run it with `./`. Outside the folder, always use `fanctl`.

Alternatively, write directly to the sysfs parameter:

```bash
echo 60 | sudo tee /sys/module/fanctl/parameters/speed
cat /sys/module/fanctl/parameters/speed
```

The speed is a percentage from 0 to 100; 0 means automatic. The module translates this into a target RPM between the fan's SMC-reported min and max.

## Building manually

```bash
make -C /usr/lib/modules/$(uname -r)/build M=$(pwd) modules
sudo insmod fanctl.ko
```

## Files

- `fanctl.c` — kernel module source
- `fanctl` — CLI script
- `install.sh` — installer
- `Makefile` — kernel build makefile
