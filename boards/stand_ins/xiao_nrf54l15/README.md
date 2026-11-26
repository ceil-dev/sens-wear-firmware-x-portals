# XIAO nRF54L15 stand-in

Runs the base firmware on a Seeed XIAO nRF54L15 (or XIAO nRF54L15 Sense) in place of
the SensWear base board. The XIAO carries the same nRF54L15 and none of the base
board's devices, so it exercises boot, Bluetooth, the GATT services and portals with
every device absent: of the base board's drivers it exercises none beyond its probe.
The XIAO's own parts are offered over portals as the object `board`.

## What the overlay changes

`xiao_nrf54l15.overlay` is applied over the base board's devicetree. Every device node
stays; only what the XIAO's own wiring needs is changed, and the XIAO's own parts are
added:

| Signal | Base board | XIAO |
| --- | --- | --- |
| Console and log | UART30 on P0.03 / P0.04, 921600 baud | UART20 on P1.09 / P1.08, the USB serial port, 115200 baud |
| Crystal load capacitors | none set | the SoC's internal ones, 16 pF, on both crystals |
| Antenna switch | none | P2.03 held high, P2.05 held low |
| `M95P_CS#` | P2.03 | P2.09 (pad D14) |
| `BHI360_CS#` | P2.05 | P2.10 (pad D13) |
| `PWR_KILL` | P1.08 | P2.08 (pad D6) |
| `MPU_IRQ#` | P1.09 | P0.00 (the button), pulled up |
| Board LED | none | P2.00, the XIAO's LED: `board.led` |
| Button | none | P0.00, shared with `MPU_IRQ#`, only read: `board.button` |
| Temperature | off | the SoC's own sensor, `&temp`: `board.temperature` |
| Accelerometer | none | the XIAO Sense's LSM6DS3TR-C at 0x6a on I2C30 (P0.04 / P0.03), powered by P0.01 held high: `board.motion` |

The XIAO's wiring is taken from Zephyr's board files for it
(`boards/seeed/xiao_nrf54l15`), not from its schematic. Leave the XIAO's pads
unconnected: the base board's other signals still drive them.

The same preset adds `xiao_nrf54l15.conf` to `prj.conf`. It sets
`CONFIG_SENSWEAR_STAND_IN_XIAO`, which builds `xiao_portals.c`, and what its
properties need.

## The object `board`

| Property | Value | Access |
| --- | --- | --- |
| `led` | true or false: the LED | read, set |
| `blink` | takes how many times, 1 to 20, and returns at once; the LED ends as `led` says | call |
| `blink_period` | ms, 50 to 2000, 300 at start: one blink, on and off | read, set |
| `button` | whether the button is held | read |
| `presses` | how many times it was pressed since start | read |
| `temperature` | the chip's temperature, in whole °C | read |
| `uptime` | seconds since start | read |
| `motion` | `x`, `y` and `z` of the accelerometer, in mg; 0 without a XIAO Sense | read |
| `stack_free` | bytes of the portals thread's stack never used | read |
| `restart` | restarts the board half a second later | call |

## Build and flash

```sh
cmake --preset senswear_nrf54l15_cpuapp_xiao
cmake --build --preset senswear_nrf54l15_cpuapp_xiao
```

The XIAO has a CMSIS-DAP debugger on its USB port, so no probe is needed. Flash with
the OpenOCD runner of [SETUP.md](../../../SETUP.md)
(`west flash -d build/app/xiao --runner openocd`), or with pyOCD, which the nRF Connect
SDK toolchain includes:

```sh
pyocd load -t nrf54l build/app/xiao/zephyr/zephyr.hex
```

The log is on the XIAO's USB serial port at 115200 baud.

## What to expect

- The firmware advertises as `Sens Wear (OOB)`, and its GATT services are listed.
- Each base-board device fails to configure and is tried again once a minute; the log
  lists it as `unconfigured`. No device stream starts.
- Over portals, `firmware`, `led`, `battery`, `imu` and `board` are listed. `battery`
  reads 0. Setting `led.color` or `imu.streams` is refused, because the device is absent.
- On a XIAO without the Sense's accelerometer, the first read of `board.motion` logs
  that the LSM6DSL did not start, and `x`, `y` and `z` read 0.

## Validation

Run once on a XIAO nRF54L15 Sense: the firmware boots, tries each absent device once a
minute, takes a Bluetooth connection, and a portals app enters `senswear`. The
property reads and sets of step 3, and everything of `board`, are not yet checked. To
validate, flash the preset, then:

1. On the serial port, the boot log reaches `Advertising as "Sens Wear (OOB)"`.
2. With a Bluetooth scanner app such as nRF Connect, find "Sens Wear (OOB)": its
   services are listed.
3. With an app that speaks portals, enter `senswear`, read every property, set
   `imu.period` to 50 and read it back, and set `led.color` to `#ff0000`: the set is
   refused.
4. Set `board.led` to true: the XIAO's LED lights. Set it to false: the LED goes out.
5. Call `board.blink` with 3: the LED blinks three times and stays out. Call it with 21:
   the call fails and says why.
6. Press the button twice and read `board.presses`: it is 2 more than before.
7. Lay the board flat and read `board.motion`: `z` is near 1000 or -1000, and `x` and
   `y` near 0. Tilt it on its side and read again: the 1000 moves to `x` or `y`.
