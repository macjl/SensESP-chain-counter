# Chain Counter for espOS

A bidirectional anchor chain counter based on [espOS](https://github.com/signalk-espOS/espOS)
with NMEA 2000 and Signal K outputs. The firmware reads the windlass commands,
a Hall sensor and a zero button, and saves the measured length to NVS so
counting can resume after a restart.

The [SensESP source](https://github.com/macjl/SensESP-chain-counter/tree/sensesp-legacy)
is available on the `sensesp-legacy` branch.

## Inputs and settings

| Input | HALMET terminal | GPIO | Action |
| --- | --- | --- | --- |
| UP | DI1 | 23 | Subtract length while raising |
| DOWN | DI2 | 25 | Add length while lowering |
| Hall sensor | DI3 | 27 | Count one turn on each debounced active edge |
| RESET | DI4 | 26 | Set the measured length to zero on a debounced press |

HALMET pin numbering is from the [Hat Labs usage guide](https://docs.hatlabs.fi/halmet/usage/).
The default gypsy circumference is **0.25 m** per Hall pulse. Each input must
stay stable for **15 ms** by default. The original active-high polarity is
the default. Select **Active low** for an input that is wired for the other
polarity. The firmware expects externally defined input levels.

After a UP or DOWN command is released, it keeps that direction for **2 s**
by default before reporting `free fall`. Hall pulses during free fall increase
the measured length. If the commands overlap, the most recently confirmed
active command sets the direction. Releasing it while the other command
remains active selects the other command.

The ESP32 build uses the HALMET defaults. The ESP32-C3 build leaves all four
GPIOs unassigned for the board's wiring. Use **Config → Chain counter** to set
four distinct GPIOs, calibrate the gypsy, or change the debounce times,
polarity, direction delays and paths. Restart to apply the settings.

## NMEA 2000

The HALMET can report chain length directly to a compatible chartplotter
over its NMEA 2000 connector, with the Wi-Fi and Signal K server offline.
It joins the bus as **Chain Counter** and sends PGN **128777** (*Anchor Windlass
Operating Status*). The message carries the chain length in 0.1 m steps and
whether recent Hall pulses indicate deployment or retrieval. After two seconds
without a confirmed pulse, the motion is reported as stopped. The PGN is sent
every 500 ms while moving and every five seconds when stationary.

On the HALMET, NMEA 2000 is enabled by default with GPIO 19 for CAN TX and
18 for CAN RX. The ESP32-C3 build leaves it disabled until the CAN pins and
transceiver are configured. Open **Config → Chain counter → NMEA 2000** to
change the CAN pins, set the windlass identifier, or disable this output.
Restart the counter after changing these settings. The local diagnostic
endpoint `/api/v1/n2k` reports bus activity and errors.
[HALMET pinout](https://docs.hatlabs.fi/halmet/hardware/) ·
[espOS NMEA 2000 documentation](https://signalk-espos.github.io/espOS/n2k/)

To run without Signal K access requests while keeping the web UI available,
turn off server discovery and clear the manual host in the **SignalK server**
settings.

## Signal K

| Default path | Value |
| --- | --- |
| `navigation.anchor.rodeDeployed` | Deployed length in metres |
| `navigation.anchor.chainDirection` | `up`, `down` or `free fall` |

Both values are sent on changes and once a second during idle periods.
The counter continues to measure and save the length when Signal K is offline.

## Optional windlass relay control on HALMET

The UP and DOWN outputs use active-high logic for a 3.3 V relay-driver input.
They default to GPIO32 and GPIO33. Supply the coils through the relay driver's
power input.
Use normally open contacts on the existing windlass control circuit. Fit
external pull-downs on the driver inputs so the contacts remain open during an
ESP32 reset. The physical cutoff and hardware interlock must cover the existing
manual controls and the relay contacts. Verify the common terminal and the
control-circuit voltage against the contactor wiring diagram.
Sense UP and DOWN at the windlass control circuit so the counter sees the
direction when either a manual switch or a relay operates the contactor.

Relay control is disabled by default. In **Config → Windlass relays**, choose
**UP relay GPIO** and **DOWN relay GPIO**, enable control and restart to apply
the settings. Choose two distinct pins from GPIO13, GPIO14, GPIO16, GPIO17,
GPIO32 and GPIO33. Both pins must be free of counter and CAN assignments.
Use indicators or disconnected relay contacts for the first test.
Set an API key in **Config → HTTP server** (`httpd.api_key`) to enable movement.

### HALMET web page

Open `http://<halmet-address>/windlass` on the boat's network and sign into
espOS. The **Windlass control** link on the espOS Status page opens the
same page. **Deployed chain** shows the local counter's current length in
metres, including when relay control is disabled. Hold **Raise** or **Lower**
to move. Release the button or change tabs to stop. If requests stop arriving,
the HALMET opens the relay when the last command expires. This page works when
the Signal K server is offline.
The status shows which relay is commanded.

### Signal K

Signal K movement also requires an approved device token and operator write
access on the Signal K server.

The writable Signal K path is `navigation.anchor.windlassControl`. It
publishes the commanded direction, an `epoch` and the HALMET's monotonic
`clockMs` every 200 ms. For a held button, use fresh state to send a PUT
value such as `{"direction":"up","epoch":42,"untilMs":12600}`, where
`untilMs` is the published `clockMs` plus 600 ms. Renew while the button
is held and send the string `"stop"` when it is released.

Each command can remain valid for at most 750 ms. Expired and superseded
commands are refused. A stop invalidates the previous epoch. An opposite
command opens both outputs and requires a fresh command after a 250 ms pause.
A Signal K disconnect stops motion started from Signal K. An OTA start stops
motion from either source, and movement requests are blocked while an OTA
operation is pending. Both interfaces share the relay interlock and can
request a stop. Verify contact opening with the physical cutoff
and check the hardware interlock against opposing manual commands before
connecting the contacts to the windlass.

## Build and first setup

The [GitHub releases](https://github.com/macjl/SensESP-chain-counter/releases)
provide signed images. Use the `merged` image for a first USB install, and the
`ota` image for an espOS device already running this project's signing key.
The ESP32 release image uses the HALMET's 16 MB layout and requires ESP32
revision 3 or newer. The ESP32-C3 release image uses the 4 MB layout and has
build and host-test coverage.

Install [ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/v6.1.1/esp32/get-started/)
using the version in [`.idf-version`](.idf-version). Run these commands from the checkout.

```sh
git submodule update --init
. "$IDF_PATH/export.sh"
idf.py set-target esp32
idf.py build
```

The HALMET build includes the espOS UI bundle in `ui/dist-gz`. If you change
`ui/status.tsx` or update the espOS submodule, regenerate it with
`bash ui/build.sh` using Node.js 24 before building the firmware.

The default ESP32 layout is 8 MB, matching the original HALMET build.
For a 4 MB ESP32 board, use
`idf.py -DCHAIN_COUNTER_FLASH_MB=4 set-target esp32` before building.
For a HALMET already running espOS with a 16 MB layout, use
`idf.py -DCHAIN_COUNTER_FLASH_MB=16 set-target esp32`.
For ESP32-C3, use `idf.py set-target esp32c3` for the default 4 MB layout.

For the first installation, connect over USB and run
`idf.py -p PORT flash monitor`. Join the `espOS-xxxx` access point shown
in the log and enter the boat's Wi-Fi settings at <http://192.168.4.1>.
Approve the device in **Security → Access Requests** on the Signal K
server. Configure the server address on the device if discovery is unavailable.
See the [espOS setup guide](https://signalk-espos.github.io/espOS/getting-started/)
and the [espOS OTA guide](https://signalk-espos.github.io/espOS/ota/) for
subsequent updates and signing key management.

See espOS's [third-party notices](espos/THIRD-PARTY-NOTICES.md) for the runtime
and bundled web UI dependencies.

## From SensESP

The migration replaces the bootloader and partition layout and requires a
USB installation. Before flashing an existing counter, record its deployed
length and calibration, including any override under `/accumulator/circum`,
then back up the flash. Keep the backup private because it may contain
Wi-Fi credentials and a Signal K token.

```sh
esptool -p PORT read-flash 0 ALL sensesp-chain-counter-backup.bin
```

espOS uses its own Wi-Fi and Signal K settings. Re-enter the counter settings
in the espOS web UI and approve the new Signal K access request. If the original
NVS entry `chain/length` is readable after the migration, the counter can use
that value. Verify the restored length against the recorded value before
relying on it. If the value was lost, bring the anchor to its reference
position and zero the counter with RESET.

## Verification

The counter logic tests run without a board.

```sh
cc -std=c17 -Wall -Wextra -Werror -pedantic -fsanitize=undefined \
  -I main main/chain_counter.c tests/chain_counter_test.c -o /tmp/chain-counter-test
/tmp/chain-counter-test
```

On the bench, check the idle and active levels, one count per Hall pulse in
both directions and in free fall, the release delays, RESET, and recovery of
the measured length after a power cycle. Verify both paths in Signal K and
check that counting continues during a network interruption.

For NMEA 2000, connect the HALMET to a powered and terminated bus before
booting. Check that the display receives PGN 128777, reports the length and
motion correctly, and keeps updating with Signal K offline.
