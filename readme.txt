XiaoWatch User Guide
=====================

Welcome to XiaoWatch — an open-source, low-power smartwatch built around the
Seeed Studio XIAO nRF52840 Sense, the Seeed Studio Round Display for XIAO,
and Zephyr RTOS.

1. Hardware & Printed Parts (v2 Parametric Case)
------------------------------------------------
Bill of Materials:
- 1x Seeed Studio XIAO nRF52840 Sense
- 1x Seeed Studio Round Display for XIAO (Rev 1.1+ recommended)
- 1x 3.7V LiPo battery with JST 1.25mm connector (~150-250 mAh)
- 1x Standard 20mm watch strap with spring bars
- 3x M2 screws (~10mm thread length; v2 case uses 2.25mm holes / 4.00mm cbore)
  (Note: legacy v1 XiaoWatch_case.stl used 3x M2.5 x 10mm)
- Optional: microSD card (FAT32) for Photos, Notes, 7D Activity, and logs
- Optional: T-7000 or RTV silicone for casual splash resistance

Recommended 3D Print Settings (cad/ folder):
- Material: PETG strongly recommended (better heat resistance than PLA)
- Layer height: 0.16mm (or 0.12mm for cleaner chamfers and lug tips)
- Walls: 3-4 perimeters | Infill: 25-40% gyroid/grid
- Main case: Print REAR-DOWN (Z=0 wrist rim on bed); light tree supports only
  under the flat underside of the internal PCB locating shelf
- Back cover: Print WRIST-DOWN (Z=0 outer back face on bed); zero supports

2. Hardware Prep & Assembly Checks
----------------------------------
1. Check XIAO orientation: USB-C port faces OUTWARD toward the 3 o'clock edge.
2. Verify Rev 1.1+ DIP switches: On the back of the Round Display, toggle BOTH
   DIP switches (KE / BAT) ON for backlight control (D6) and battery sense (A0).
3. Check LiPo polarity: Confirm red (+) and black (-) leads match the + and -
   markings next to the Round Display's JST 1.25mm connector.
4. Flip the side power switch ON before assembly: Tight clearance inside the
   case can catch the switch nub during insertion. Always flip it ON first.
5. Case assembly & screws: Slide electronics in from the front, aligning the
   3 brass standoffs with the case holes. Attach the v2 back cover with
   3x M2 screws (verify depth before fully tightening).

3. Flashing the Firmware (zephyr.uf2)
-------------------------------------
1. Download and unzip the latest XiaoWatch zephyr.uf2 release.
2. Connect the watch with a data-capable USB-C cable.
3. Double-tap the tiny Reset button next to USB-C (or hold DFU in Settings).
4. A removable USB drive named XIAO-SENSE will appear.
5. Drag and drop zephyr.uf2 onto XIAO-SENSE.
6. The watch disconnects and reboots automatically.

4. Setting Up Gadgetbridge (Android)
------------------------------------
XiaoWatch uses BLE with the open-source Gadgetbridge app (Bangle.js / Espruino
protocol). No cloud account or proprietary app is required.

1. Install Bangle.js Gadgetbridge (Google Play / F-Droid) or standard
   Gadgetbridge (F-Droid).
2. Tap + in Gadgetbridge, select XiaoWatch, accept Bluetooth pairing, and tap
   Yes if Android prompts for Companion Device pairing.
3. Enable Auto-Reconnect: Menu -> Settings -> Connect when Bluetooth is on and
   Reconnect automatically.
4. Grant Notification Access (Settings -> Notification Settings) for alerts and
   media controls.
5. Weather (optional): Install Breezy Weather and enable Gadgetbridge sharing.
6. Calendar (optional): Gadgetbridge -> XiaoWatch gear icon -> Device specific
   settings -> enable Sync Calendar. Tap Sync in the watch Calendar applet.

5. Using Your XiaoWatch
-----------------------
Waking & Sleeping:
- Wrist-raise wake via onboard 6-axis IMU (long-press Wake in Settings to run
  the 2-rep lift-to-wake calibration routine).
- Touch wake, smooth PWM fade ramps, 2s pre-sleep dim warning, and automatic
  night brightness cap (25% between 22:30-06:30).

5-Panel Navigation Cross:
- Center (Watch Faces): Pilot, Digital, and Orbital. Long-press to cycle.
  Tappable complications:
  * Weather pill -> Weather applet
  * Date/Calendar pill -> Calendar applet (today)
  * Steps -> Activity drawer
  * Battery -> Settings/Power (long-press toggles % vs icon)
  * "Now Playing" pill -> Media applet
- Swipe Down (Notifications): Paged alerts with app-colored accents & dismiss.
- Swipe Up (Activity): Today | 24H | 7D views (7D reads /DAILY.CSV from SD).
- Swipe Right (Settings & Power): Config | Power switcher (vertical swipe),
  timeout, brightness, 12H/24H, Wake (long-press to calibrate), BLE ON/OFF, DFU,
  and 5-day battery sparkline / remaining time.
- Swipe Left (App Launcher): 10 lazy-loaded applets:
  1. Weather (F/C toggle, Hi/Lo, humidity, rain, wind)
  2. Alarms (3 NVS slots, HH:MM editor, snooze +5m)
  3. Timer (Stopwatch MM:SS.d + lap & Countdown 1/3/5/10/15m, survives sleep)
  4. Calendar (Outlook 365-style Day | Wk | Mo; swipe up/down to cycle views)
  5. Media (play/pause, skip, volume)
  6. Find Phone (rings phone over BLE)
  7. Faces & Style (face picker, 5 accent themes, Night Red Off/Auto/On, Dual TZ)
  8. Slot & Haptics (SD+USB vs uSonicSD, Both/Vibe/Mute, test patterns)
  9. Photos (RGB565 album from /PHOTOS/ via scripts/img_to_watch.py)
  10. Notes (pocket reference cards from /NOTES.TXT)

microSD Storage (SD+USB Mode):
- /PHOTOS/      240x240 RGB565 images
- /NOTES.TXT    Plain-text pocket cards
- /HEALTH.CSV & /DAILY.CSV   Step & battery history logs
- /WATCH.LOG    Diagnostic sleep/wake flight recorder

6. Charging, Care & Water Resistance
------------------------------------
- Charge with a standard 5V USB-C cable (internal slide switch must be ON).
  For small ~150-200 mAh LiPo cells, unplug once charging completes.
- NOT WATERPROOF: XiaoWatch is not water resistant out of the box. Optional
  T-7000 or RTV silicone around the bezel rim and v2 back flange groove can
  help with light splashes, but do not shower, swim, or submerge it.
- Avoid hot car dashboards / direct summer sun (PETG handles heat better than PLA).

7. Audio & Haptics (uSonicSD)
-----------------------------
The stock Round Display has no speaker or vibration motor. Install the drop-in
uSonicSD card in the microSD slot for chimes, alarms, and haptic alerts, then
switch modes in Slot & Haptics. Without uSonicSD, alarms and timers use pulsing
full-screen visual modals.

8. Troubleshooting
------------------
- Blank screen after flashing: Check side power switch and Rev 1.1+ D6 DIP switch.
- XIAO-SENSE drive missing: Use a data-capable USB-C cable and double-tap Reset
  briskly (or hold DFU in Settings).
- Battery % reads 0%: Verify A0/BAT DIP switch is ON and battery is plugged in.
- Calendar malformed JSON: Update to latest zephyr.uf2 (23dcff6+).
- No notifications: Disable Android battery optimization for Gadgetbridge and
  verify Notification Access.
- Won't reconnect: Enable Reconnect automatically in Gadgetbridge and accept
  Companion Device pairing.
- Gets warm immediately on battery: REVERSED LiPo JST polarity — unplug
  immediately and swap red/black pins in the JST 1.25mm housing.
- Wrist-wake too sensitive/reluctant: Long-press Wake in Settings to calibrate.
