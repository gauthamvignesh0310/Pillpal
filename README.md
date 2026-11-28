```markdown
# PillPal

A low-cost smart pill dispenser for elderly people who take daily medicines.
A caregiver (son, daughter or family member) sets the schedule. The elder presses only **BF** (before food) or **AF** (after food).

**Status:** Prototype. The software runs in the Wokwi simulator on an ESP32. It has not yet been built with real hardware or tested with real tablets.

> **Not a medical device.** PillPal follows a schedule that a caregiver enters from a doctor's prescription. It makes no medical claims, does not recommend medicines or doses, and does not replace a doctor or pharmacist.

## The problem

Elderly people with blood pressure, diabetes or heart conditions often forget doses or cannot tell which medicine to take. Some medicines are taken before food, some after food, and some at fixed times of day. Imported dispensers cost Rs 5,000 to 15,000. PillPal aims to be far cheaper.

## How it works

**For the caregiver (set up once, then adjust as needed):**
- Load each medicine into its own box, as tablets come from the pharmacy.
- Use the buttons and the small OLED screen to set, for each box:
  - whether it is taken before food (BF) or after food (AF),
  - the time slots (Morning, Afternoon, Night), in any combination,
  - the number of tablets per dose,
  - the stock count.
- Settings are protected by a PIN.

**For the elder:**
- Press **BF** or **AF**.
- The device reads the clock, finds the matching slot, and drops all the tablets for that slot into one tray.
- A reminder sounds if the AF dose is not taken after a BF dose.

## Safety rules built into the design

- Each slot can be dispensed only once for BF and once for AF (lockout).
- Pressing outside an allowed time shows "Not time yet" and the next dose time.
- If stock is too low for any medicine in a slot, the whole dose is refused and the family is told.
- Settings are saved in the ESP32's flash memory, so they survive a power cut.
- Every dispense, refusal and settings change is written to an event log (last 50 events).
- Time is always shown in 12-hour format with AM or PM.

## Current features (Wokwi simulation)

- 3 medicine boxes (the firmware supports up to 12)
- Home screen with the time, the session and a greeting:
  - 4:00 AM to 11:59 AM: Good Morning
  - 12:00 PM to 4:59 PM: Good Afternoon
  - 5:00 PM to 6:59 PM: Good Evening
  - 7:00 PM to 3:59 AM: Have a Good Night
- PIN-protected settings (long-press SEL on the home screen)
- Per-box settings for timing, slots, tablets per dose and stock
- Reminder after a BF dose, with snooze
- Manual clock setting, in the Settings menu or with the serial command `set`
- Boot self-test (clock, store, servo pin, stock, buttons)
- Serial commands for testing (see below)

## Phase status

| Phase | Content | Status |
|---|---|---|
| 0 | Setup, specification, tablet types, caliper | In progress |
| 1 | Dispensing logic (Wokwi) | Done |
| 2 | OLED menu, PIN, saved settings | Done (in simulation) |
| 3 | Real clock, slot windows, midnight-safe lockout | Done (in simulation) |
| 4 | Drop counting with IR sensor | Planned for real hardware |
| 5 | Clean code for 12 boxes, self-test, event log | Done (in simulation) |
| 6 | Mechanical pocket (metering plate design) | Not started |
| 7 | Real hardware, 3 boxes on breadboard | Not started |
| 8 | Reliability testing | Not started |
| 9 | User testing with elders and caregivers (Hindi and English) | Not started |
| 10 | Remote alerts (Telegram, WhatsApp or SMS) | Not started |
| 11 | PCB, enclosure, 12-box version | Not started |
| 12 | Pilot with families, regulation, data privacy, pricing | Not started |

## Repository layout

- `wokwi/`: simulation files (`sketch.ino`, `diagram.json`, `libraries.txt`)
- `firmware/`: hardware firmware (later)
- `cad/`: mechanical designs (later)
- `pcb/`: circuit board files (later)
- `docs/`: specification and notes
- `tests/`: test tables and results

## Run the simulation

1. Open the Wokwi project: _add your Wokwi share link here_
   (or create a new ESP32 project in Wokwi and copy the three files from `wokwi/`).
2. Press **Play**.
3. In the Serial Monitor, type `set 2025 06 14 08 00` and press Enter. The clock shows 8:00 AM.
4. Press **BF** to dispense Med A.

## Serial commands (for testing)

Type these in the Serial Monitor. Remove or protect them before any real family use.

- `set YYYY MM DD HH MM`: set the clock using 24-hour numbers (`set 2025 06 14 13 00` means 1:00 PM)
- `now`: show the current time and session
- `stock BOX N`: set stock for a box (for example, `stock 1 30`)
- `log`: print the event log, oldest first
- `pins`: show which buttons are pressed
- `selftest`: run the self-test again
- `servotest`: move each servo once, one at a time
- `beep`: test the buzzer
- `factory`: restore default settings

## Testing

The test table for the current version is in `tests/phase5_tests.md`.
Software tests only prove the logic. They do not prove that single tablets drop correctly, that servos work under load, or that power dips do not reset the device. Those need physical tests with real tablets.

## Default settings

- PIN: `1234`. **Change it before any real use.**
- Follow-up reminder: 30 minutes after a BF dose (the firmware can be set to 30 seconds for quick testing with `FAST_TEST`).
- Snooze: 10 minutes.

## Known limitations

- The Wokwi simulation does not model tablet drops, servo power, jams or real clock drift.
- Stock is reduced once per servo move, not per confirmed tablet, until drop counting is added (Phase 4).
- The PIN is stored in plain text in flash. A retry limit is needed before any sale.
- The reminder timer is kept in RAM. A reset during the 30-minute wait cancels it. Saving it to flash is planned.
- Dispensing does not prove that the elder took the tablet.
- The device has not been reviewed by a regulator or tested with real users.

## Roadmap

See the phase table above and the detailed plan in `docs/`.

## Contributing and feedback

This is a learning and prototype project. Feedback from caregivers, elders, pharmacists, engineers and doctors is very welcome. Please open an issue to share ideas or report problems.

Please do not upload real patient information, prescriptions, medicine label photos, Wi-Fi passwords or API keys.

## License

Not yet chosen. Until a license is added, the code may not be reused without permission.

## Author

_Your name, college and contact details_
```
