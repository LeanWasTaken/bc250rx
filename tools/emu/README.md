# Emulation probes

Throwaway tools used to check the receiver's USB identity against a real Linux
host without hardware. They need the `dummy_hcd` and `raw_gadget` kernel
modules and root.

- `vgadget.c`: emulates a USB device on `dummy_hcd` through `raw_gadget` and
  logs every control request and OUT packet.
  - `gip`: the real Xbox Series wired descriptors (045e:0b12, bcdDevice 0x050f).
  - `gipvendor`: the same plus an extra vendor interface 3.
  - `gipvendor --minimal`: the receiver layout, interface 0 GIP and interface 1
    vendor side channel, without the audio interfaces.
  - `dualsense`: a DualSense (054c:0ce6) USB HID device.
- `evread.c`: prints key events and counts absolute-axis events on an evdev
  node for N seconds.
- `sdl_probe.c`: opens the first gamepad through SDL3 and reports what SDL sees.

## Build and run on the BC250

```sh
mkdir -p /tmp/bc250-emu && scp tools/emu/*.c bc250:/tmp/bc250-emu/
# on the BC250
cd /tmp/bc250-emu
gcc -O1 -Wall -pthread -o vgadget vgadget.c
gcc -O1 -o evread evread.c
gcc -O1 -o sdl_probe sdl_probe.c $(pkg-config --cflags --libs sdl3)
sudo modprobe dummy_hcd is_high_speed=0 is_super_speed=0 && sudo modprobe raw_gadget
sudo ./vgadget gipvendor --minimal 20
sudo ./evread /dev/input/eventN 12   # the node xpad created for the emulated device
sudo modprobe -r dummy_hcd; sudo modprobe -r raw_gadget
```
