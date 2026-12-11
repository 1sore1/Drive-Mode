# Drive Mode 0.1.2

[Русская версия](README.md)

Drive Mode is an experimental app for the BMW X3 F25 with NBT Evo, iDrive 6 and NBT Manager. Basic, Live and Diagnostics ship in one package, `drivemode-diagnostics-0.1.2.nbt`.

> **Installation can brick NBT Evo. A drivetrain control failure can affect xDrive and stability control and leave the vehicle undriveable. Test only while parked.** See the [disclaimer](DISCLAIMER.md).

| Screen | Purpose |
|---|---|
| **Basic** | Request that the transfer-case clutch open, or return to the factory AWD target. |
| **Live** | Request RWD on a fresh transition to DSC OFF and return to AWD in Comfort or Sport+. The enabled setting persists across head-unit restarts. |
| **Diagnostics** | Check ECU compatibility, read DSC and VTG fault codes, and run a test cycle while parked. |

## Compatibility

| ECU | Diagnostic address | F150 identifier |
|---|---|---|
| DSC (stability control) | `0x29` | `0F1620` |
| VTG (transfer case) | `0x19` | `0F1480` |

Drivetrain control was tested on one BMW X3 F25 with this ECU pair. Before issuing a command, Drive Mode checks that both ECUs match the complete [F101 software fingerprints](src/report/compatibility.hpp). To check a car, open **Diagnostics → Check compatibility**. The check is read-only and reports the identifiers, the result and the reason for each ECU.

Drive commands require **Park, zero vehicle speed and a running engine**. Opening the clutch can trigger a stability-control warning. The displayed drivetrain target comes from diagnostic responses. DSC and ABS behavior on the move and actual axle torque remain unverified. The changes in 0.1.2 have not been tested on the vehicle.

## Installation

Install NBT Manager on the iDrive 6 head unit and pair its mobile app. See the [NBT Manager installation guide](https://github.com/NBTFoundry/manager/blob/83a597a385f740b68adea860f808ebd790b9a133/docs/install-flow.md).

1. Download `drivemode-diagnostics-0.1.2.nbt` and `developer-public.pem` from the GitHub release to your phone.
2. On first install, open **Car → Manage → Developer keys → Pick a key file** and choose `developer-public.pem`. Verify that iDrive shows the fingerprint `d3ee e4d5 4a1b 3aed` before accepting the key. If the key is already installed, proceed to the next step.
3. Import the `.nbt` package in the NBT Manager mobile app, send it to the head unit, and confirm the install or update in **App Manager** on iDrive.
4. Open **Drive Mode** and run **Diagnostics → Check compatibility** while parked. If the result is `Compatible`, keep the transmission in **P**, engage the parking brake and leave the engine running for the first check. In Basic, select **RWD → Select RWD**, then **Return AWD** and wait for `AWD target verified`.
5. To start Live with the head unit, select **Live → Enable Live** and turn on **Start with the car** in the Drive Mode settings in NBT Manager. The background service waits for Comfort or Sport+ and then a fresh transition to DSC OFF.

[Installation and parked checks (Russian)](docs/INSTALL_RU.md) · [Building from source (Russian)](docs/DEVELOPMENT_RU.md) · [0.1.2 release notes (Russian)](docs/RELEASE_0.1.2.md)

## License

Drive Mode is licensed under [MPL-2.0](LICENSE). Third-party notices and licenses are in [legal/NOTICE.txt](legal/NOTICE.txt) and [LICENSES](LICENSES).
