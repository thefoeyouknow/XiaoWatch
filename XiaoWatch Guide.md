# **XiaoWatch User Guide**

Welcome to **XiaoWatch**—an open-source, low-power smartwatch built around the **Seeed Studio XIAO nRF52840 Sense**, the **Seeed Studio Round Display for XIAO**, and **Zephyr RTOS**.

---

## **1. Hardware & Printed Parts (v2 Parametric Case)**

### **Bill of Materials**
* **1 ×** Seeed Studio **XIAO nRF52840 Sense**
* **1 ×** Seeed Studio **Round Display for XIAO** (Rev 1.1+ recommended)
* **1 ×** 3.7 V LiPo battery with JST 1.25 mm connector (~150–250 mAh fits comfortably inside the case)
* **1 ×** Standard **20 mm watch strap** with spring bars
* **3 × M2 screws** (~10 mm thread length; v2 case uses `2.25 mm` clearance holes and `4.00 mm` counterbores) *(Note: legacy v1 `XiaoWatch_case.stl` used 3 × M2.5 × 10 mm)*
* *Optional:* **microSD card** (FAT32) for Photos, Pocket Notes, 7-day Activity history, and flight logs
* *Optional:* **T-7000** or **RTV silicone** adhesive/sealant for splash resistance around the bezel and back-cover flange groove

### **Recommended 3D Print Settings**
Files are located in `cad/` (`xiaowatch_case_v2.stl`, `xiaowatch_back_v2.stl`, `xiaowatch_case_AI.3mf`, and parametric source `xiaowatch_case_AI.scad`).

| Setting | Recommendation |
| :---- | :---- |
| **Material** | **PETG** strongly recommended (better heat resistance and slight flex than PLA) |
| **Layer Height** | **0.16 mm** (or **0.12 mm** for crisp chamfers and lug tips) |
| **Walls / Perimeters** | **3–4 walls** for rigid lugs and strong screw bosses |
| **Infill** | **25–40%** gyroid or grid |
| **Main Case Orientation** | **Rear-down** (`Z=0` wrist rim on bed) — lugs sit flush with zero lug supports |
| **Main Case Supports** | Light **tree supports** only under the flat underside of the internal PCB locating shelf |
| **Back Cover Orientation** | **Wrist-down** (`Z=0` outer back face on bed) — **zero supports** |

---

## **2. Hardware Prep & Assembly Checks**

Before assembling and powering on your watch for the first time, double-check these five details to avoid the most common Round Display snags:

1. **Check the XIAO Orientation:** When seating the XIAO nRF52840 Sense onto the Round Display, make sure the **USB-C port faces outward** toward the 3 o'clock edge of the display. Inserting it backward can damage the boards.
2. **Verify the Rev 1.1+ DIP Switches:** On the back of the Round Display (rev 1.1 and newer), locate the tiny 2-bit DIP switch (`KE` / `BAT`). Ensure **both switches are toggled ON** so the firmware can control the screen backlight (`D6`) and read battery voltage (`A0`).
3. **Check LiPo Battery Polarity:** Not all 2-pin JST 1.25 mm LiPo batteries are wired the same way. Confirm that the **red (+)** and **black (-)** leads match the `+` and `-` markings next to the Round Display's battery connector before plugging it in.
4. **Flip the Side Power Switch ON Before Assembly (Clearance Warning):** The tiny slide switch on the edge of the Round Display controls battery power and has a tight fit inside the case—**watch out for interference during assembly, as the switch nub can catch and break off.** Always flip the switch **ON** *before* installing the electronics into the case. *(Note: the XIAO can still be powered and flashed via USB-C while the switch is OFF, which can make the display appear dead once unplugged.)*
5. **Case Assembly & Screws:** Slide the watch electronics into the case **from the front**. The Round Display's three brass standoffs seat into the case alignment holes to lock orientation. Install the v2 back cover (note the `+0.25 mm` XIAO/USB-C relief pocket) and secure with **3 × M2 screws**. *(Tip: test screw depth before fully tightening so screws don't bottom out against the display stack.)*

---

## **3. Flashing the Firmware**

XiaoWatch ships as a pre-compiled `.uf2` file (`zephyr.uf2`)—no Arduino IDE or build toolchain required.

1. Download and unzip the latest **XiaoWatch** `zephyr.uf2` release.
2. Connect the XIAO nRF52840 Sense to your computer using a **data-capable USB-C cable**.
3. **Double-tap the tiny Reset button** next to the USB-C port (two quick clicks within half a second)—or, if already running XiaoWatch, swipe left to **Settings** and **press & hold `DFU`**.
4. A removable USB drive named **XIAO-SENSE** will appear on your computer.
5. Drag and drop `zephyr.uf2` onto the **XIAO-SENSE** drive.
6. The drive automatically disconnects and the watch reboots into XiaoWatch.

---

## **4. Setting Up Gadgetbridge (Android)**

XiaoWatch communicates over Bluetooth Low Energy (BLE) using the open-source **Gadgetbridge** app (**Bangle.js / Espruino protocol**). No cloud account or proprietary app is required.

### **Step 1: Install Gadgetbridge**
* Install **Bangle.js Gadgetbridge** (Google Play or F-Droid) or standard **Gadgetbridge** (F-Droid).

### **Step 2: Pair Your Watch**
1. Make sure XiaoWatch is powered on and not connected to another device.
2. Open Gadgetbridge and tap the **`+`** button to scan.
3. Select **XiaoWatch** from the discovered devices list.
4. Accept the Bluetooth pairing prompt, and tap **Yes** if Android asks to pair it as a **Companion Device** (prevents Android from killing the background link).
5. Once connected, Gadgetbridge automatically syncs the current date, time, and timezone offset.

### **Step 3: Enable Features**
* **Auto-Reconnect:** Menu (`≡`) → **Settings** → enable **Connect to Gadgetbridge device when Bluetooth is turned on** and **Reconnect automatically**.
* **Notifications:** Grant Gadgetbridge **Notification Access**, then choose which apps push alerts under **Settings → Notification Settings**.
* **Media Controls:** Grant notification/media access so your watch shows the live track/artist and sends play/pause/skip/volume commands.
* **Weather *(optional)*:** Standard Gadgetbridge does not request internet permission. Install a compatible weather provider such as **Breezy Weather** and enable **Gadgetbridge data sharing** in its settings.
* **Calendar *(optional)*:** Open the gear icon on **XiaoWatch** inside Gadgetbridge → **Device specific settings** → enable **Sync Calendar**. Then tap **Sync** in the watch's **Calendar** applet.
* **Connection Test:** Menu (`≡`) → **Debug** to send a test notification or trigger **Find My Watch**.

---

## **5. Using Your XiaoWatch**

### **Waking, Sleeping & Wrist-Wake Calibration**
* **Wrist-Raise Wake:** Raise and rotate your wrist naturally to wake the screen using the XIAO's onboard 6-axis IMU.
* **Custom Wrist-Wake Calibration:** In **Settings** (swipe left), **long-press `Wake`** to launch the guided 2-rep lift-to-wake calibration routine (saved to NVS).
* **Touch Wake:** Tap the display to wake or extend the timeout.
* **Auto-Sleep & Night Dim:** Smooth PWM wake/sleep fade ramps, 2-second pre-sleep dim warning, and an automatic night-time brightness cap (**25%** between `22:30–06:30`).

### **5-Panel Navigation Cross**
* **Center — Watch Faces:** Choose between **Pilot** (analog Flieger), **Digital** (58 px tabular DIN), and **Orbital** (minimalist sweep arcs). **Long-press** the face to cycle faces quickly.
  * **Tappable Complications:** Tap **Weather** → Weather applet; tap **Date/Calendar pill** → Calendar applet (today); tap **Steps** → Activity drawer; tap **Battery** → Settings/Power (*long-press toggles `%` vs battery icon*); tap **"Now Playing" pill** → Media applet.
* **Swipe Down — Notifications:** Paged notification cards with app-colored accents and dismiss controls.
* **Swipe Up — Activity:** `Today | 24H | 7D` views with step goal stepper, direct-drawn 24-hour bar chart, and 7-day microSD history chart (`/DAILY.CSV`).
* **Swipe Right — Settings & Power:** `Config | Power` switcher (vertical swipe toggles) for screen timeout, brightness, `12H/24H`, Wrist Wake (long-press to calibrate), BLE radio ON/OFF, **DFU** bootloader trigger, and 5-day battery sparkline / remaining-time estimate.
* **Swipe Left — App Launcher:** Curved wheel hosting 10 lazy-loaded applets:
  1. **Weather** — Live meteocon, temp (`F`/`C` tap toggle), Hi/Lo, humidity, rain chance, wind.
  2. **Alarms** — 3 NVS-persisted alarms with inline `HH:MM` editor, snooze (`+5m`), and visual/haptic ringing modal.
  3. **Timer** — Dual-mode **Stopwatch** (`MM:SS.d` + lap/reset) and **Countdown Timer** (`1m/3m/5m/10m/15m` presets, survives sleep and wakes the watch on expiry).
  4. **Calendar** — Outlook 365-style **`Day | Wk | Mo`** views (swipe **up/down** inside Calendar to cycle views!).
     * **Day:** Pinned `ALL DAY` banner + stacked left-accent-bar event cards.
     * **Week:** 7-column `06:00–22:00` time-block grid with all-day band, red now-line, and tappable day preview.
     * **Month:** Compact `7×6` grid with today circle and event dots; tap any day to jump to Day view.
  5. **Media** — Play/Pause, Prev/Next, and Volume arc/stepper.
  6. **Find Phone** — Rings your phone over BLE.
  7. **Faces & Style** — Watch face selector, **5 NVS-persisted accent themes** (`Cyan`, `Amber`, `Emerald`, `Crimson`, `Ice`), **Night Red** monochrome mode (`Off | Auto 22:30–06:30 | On`), and **Travel / Dual TZ** offset (`-12h .. +12h`).
  8. **Slot & Haptics** — Switch between **SD + USB Mass Storage** and **µSonicSD** mode, select alert mode (`Both | Vibe | Mute`), and test chime/haptic patterns.
  9. **Photos** — Full-screen RGB565 photo album loaded from `/PHOTOS/` on the microSD card (convert images with `scripts/img_to_watch.py`).
  10. **Notes** — Pocket reference cards read from `/NOTES.TXT` on the microSD card.

### **microSD Features & USB Mass Storage**
When plugged into a PC in **SD + USB** mode, the microSD card mounts directly as a removable drive:
* **`/PHOTOS/`** — Drop converted `240×240` raw RGB565 images here.
* **`/NOTES.TXT`** — Plain-text pocket cards for quick wrist lookup.
* **`/HEALTH.CSV` & `/DAILY.CSV`** — Automatic step, battery, and daily summary logs.
* **`/WATCH.LOG`** — Diagnostic sleep/wake and battery flight recorder.

---

## **6. Charging, Care & Water Resistance**

* **Charging:** Plug a standard 5 V USB-C cable into the watch's USB-C port. As long as the internal slide switch was left **ON** during assembly, charging is handled automatically. For compact `~150–200 mAh` LiPo cells, unplug once charging finishes rather than leaving it plugged in indefinitely.
* **NOT WATERPROOF:** Out of the box, XiaoWatch is **not water resistant**. The 3D-printed case, display bezel, and open USB-C cutout have no factory seals. Optional **T-7000** or **RTV silicone** around the front bezel rim and the v2 back-cover flange groove can improve casual splash resistance, but **do not** shower, swim, or submerge the watch.
* **Heat & Sun:** Avoid leaving PLA-printed cases on hot dashboards or in direct summer sun. **PETG** handles warm weather far better.

---

## **7. Audio & Haptics (µSonicSD)**

The stock Round Display does not include a speaker or vibration motor. XiaoWatch supports audible chimes, alarms, and haptic alerts via the drop-in **µSonicSD** expansion card (slides into the Round Display's microSD slot to add a Class-D speaker amp and coin vibration motor driver without increasing case thickness).

In **Slot & Haptics**, toggle between **SD + USB** and **µSonicSD** mode (reboots cleanly to apply pin-muxing). Without µSonicSD installed, alarms and timers automatically use full-screen pulsing visual modals.

---

## **8. Troubleshooting**

| Symptom | Likely Cause | Fix |
| :---- | :---- | :---- |
| **Blank screen after flashing** | Side power switch is OFF, or Rev 1.1+ DIP switch is OFF. | Verify the Round Display's side switch is ON (before sealing the case) and confirm the backlight DIP switch (`D6`) is ON. |
| **XIAO-SENSE drive won't appear** | Charge-only USB cable, or Reset double-tap timing. | Use a data-capable USB-C cable and double-tap Reset briskly (or hold **`DFU`** in Settings). |
| **Battery % reads 0% or never changes** | Battery sense DIP switch is OFF, or battery unplugged. | Verify the `A0 / BAT` DIP switch on the back of the Round Display is toggled ON. |
| **Calendar sync shows malformed JSON** | Running firmware older than `23dcff6`. | Update to the latest `zephyr.uf2` (includes `"ids":[]` and `force_calendar_sync_start`). |
| **Notifications aren't arriving** | Missing Android permissions or battery optimization. | Disable battery optimization for Gadgetbridge in Android Settings and confirm Notification Access is enabled. |
| **Watch won't reconnect** | Auto-reconnect disabled or Companion Device skipped. | Enable **Reconnect automatically** in Gadgetbridge Settings, or re-pair and accept the Companion Device prompt. |
| **Watch gets warm when plugging in battery** | **Reversed LiPo JST polarity.** | **Unplug immediately!** Swap the red and black pins in the JST 1.25 mm housing before reconnecting. |
| **Wrist-wake feels too sensitive or reluctant** | Default IMU thresholds don't match your arm motion. | Swipe left to **Settings** and **long-press `Wake`** to run the 2-rep calibration routine. |
