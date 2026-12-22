# **XiaoWatch User Guide**

Welcome to **XiaoWatch**—an open-source, low-power smartwatch built around the **Seeed Studio XIAO nRF52840 Sense**, the **Seeed Studio Round Display for XIAO**, and **Zephyr RTOS**.

## **1\. Hardware Prep & Assembly Checks**

Before assembling and powering on your watch for the first time, double-check these five hardware and assembly details to avoid the most common Round Display snags:

1. **Check the XIAO Orientation:** When seating the XIAO nRF52840 Sense onto the Round Display, make sure the **USB-C port faces outward** toward the edge of the display. Inserting it backward can damage the boards.  
2. **Verify the Rev 1.1+ DIP Switches:** On the back of the Round Display (rev 1.1 and newer), locate the tiny 2-bit DIP switch (KE / BAT). Ensure both switches are toggled **ON** so the firmware can control the screen backlight (D6) and read battery voltage (A0).  
3. **Check LiPo Battery Polarity:** Not all 2-pin JST 1.25mm LiPo batteries are wired the same way. Confirm that the **red (\+)** and **black (\-)** leads match the \+ and \- markings next to the Round Display's battery connector before plugging it in.  
4. **Flip the Side Power Switch ON Before Assembly (Clearance Warning):** The tiny slide switch on the edge of the Round Display controls battery power, and it has a tight fit inside the case—**watch out for a space conflict during assembly, as the switch nub can catch and break off.** Always make sure the switch is flipped **ON** *before* installing the electronics into the case. If the switch nub does break off while in the ON position, there is **no impact on usability**, since the switch is inaccessible inside the assembled case anyway. *(Note: the XIAO can still be powered and flashed via USB-C while the switch is OFF, which can make the display appear dead once you unplug it.)*  
5. **Case Assembly & Screw Selection:** Slide the watch electronics into the case **from the front**. The Round Display's **brass standoffs** seat into three alignment holes inside the case to lock orientation and prevent the board stack from separating. Sandwich the entire assembly together from the back using **3 x M2.5 screws** with a threaded section approximately **10mm long** (M2.5 x 10mm). *(Tip: Check screw depth before fully tightening—screws that are too long can bottom out against the display stack, while shorter screws may not catch enough threads.)*

## **2\. Flashing the Firmware**

XiaoWatch ships as a pre-compiled .uf2 file—no Arduino IDE or build toolchain required.

1. Download and unzip the latest XiaoWatch .uf2 archive.  
2. Connect the XIAO nRF52840 Sense to your computer using a **data-capable USB-C cable**.  
3. **Double-tap the tiny Reset button** next to the USB-C port (two quick clicks within half a second).  
4. A removable USB drive named **XIAO-SENSE** will appear on your computer.  
5. Drag and drop the .uf2 file onto the XIAO-SENSE drive.  
6. The drive will automatically disconnect and the watch will reboot into XiaoWatch.

## **3\. Setting Up Gadgetbridge (Android)**

XiaoWatch communicates over Bluetooth Low Energy (BLE) using the open-source **Gadgetbridge** app (Bangle.js / Espruino protocol). No cloud account or proprietary app is required.

### **Step 1: Install Gadgetbridge**

* Install **Bangle.js Gadgetbridge** (available on Google Play or F-Droid) or standard **Gadgetbridge** (F-Droid).

### **Step 2: Pair Your Watch**

1. Make sure XiaoWatch is powered on and not connected to another device.  
2. Open Gadgetbridge and tap the **\+** button in the bottom-right corner to scan.  
3. Select **XiaoWatch** from the discovered devices list.  
4. Accept the Bluetooth pairing prompt, and tap **Yes** if Android asks to pair it as a **Companion Device** (this prevents Android from killing the background connection).  
5. Once connected, Gadgetbridge will automatically sync the current date and time to the watch.

### **Step 3: Enable Features**

* **Auto-Reconnect:** Open the top-left menu (≡) → **Settings** → enable **Connect to Gadgetbridge device when Bluetooth is turned on** and **Reconnect automatically**.  
* **Notifications:** Grant Gadgetbridge **Notification Access** when prompted, then choose which apps can push alerts under **Settings → Notification Settings**.  
* **Media Controls:** Grant Gadgetbridge notification/media access so your watch can display current track info and send play/pause/skip commands to your phone.  
* **Weather *(optional)*:** Standard Gadgetbridge does not request internet permission by design. To push local weather to XiaoWatch, install a compatible companion weather app such as **Breezy Weather** and enable **Gadgetbridge data sharing** in its settings.  
* **Connection Test:** Open the top-left menu (≡) → **Debug** to send a test notification or trigger **Find My Watch**.

## **4\. Using Your XiaoWatch**

### **Waking & Sleeping**

* **Wrist-Raise Wake:** Raise and rotate your wrist naturally to wake the screen using the XIAO's onboard 6-axis IMU.  
* **Touch Wake:** Tap the display to wake or keep the screen active while interacting with it.  
* **Auto-Sleep:** After a brief period of inactivity, the display automatically powers down and the nRF52840 drops into Zephyr low-power sleep to maximize multi-day battery life.

### **Everyday Controls & Features**

* **Navigating Screens:** Use touch taps and swipes to move between the main watchface, incoming notifications, media controls, and weather/status views.  
* **Notifications:** When paired with Gadgetbridge, new phone notifications appear on the watch so you can glance at messages and alerts without pulling out your phone.  
* **Media Controls:** Play, pause, and skip tracks playing on your phone directly from the watch's media screen.  
* **Weather & Time Sync:** Time stays synced automatically whenever the watch connects to Gadgetbridge. If you have a compatible weather provider (like Breezy Weather) linked to Gadgetbridge, current conditions update automatically in the background.

### **Charging & Battery Care**

* **Charging:** Plug a standard 5V USB-C cable into the watch's USB-C port. As long as the internal slide switch was left **ON** during assembly, the onboard charging circuit handles charging automatically.  
* **Small LiPo Tip:** If you are using a compact \~150–200 mAh LiPo cell, unplug the watch once charging finishes rather than leaving it on a charger overnight or indefinitely.  
* **Firmware Updates:** You can update XiaoWatch at any time by plugging in via USB-C and repeating the UF2 flashing steps in Section 2\.

### **Care & Water Resistance Warning**

**NOT WATER RESISTANT:** XiaoWatch is **not water resistant in any way**. The 3D-printed case, display bezel, and exposed USB-C cutout have no seals or gaskets. **Do not** wear it in the shower, while swimming, in heavy rain, or while washing dishes—and avoid heavy sweat soaking into the USB-C port. If it does get wet, unplug any cable immediately, power it down if possible, and let it dry completely before using or charging it again.

* **Heat & Sun:** If your case is printed in PLA, avoid leaving the watch on a hot car dashboard or in direct summer heat, as the shell can warp (PETG handles warm weather much better).

## **5\. Audio & Haptics (µSonicSD — Coming Soon)**

The stock Round Display does not include a speaker or vibration motor. Support for audible alarms, chimes, and haptic alerts is designed around the upcoming **µSonicSD** expansion card—a drop-in PCB that slides into the Round Display's unused MicroSD slot to add a Class-D speaker amp and coin vibration motor driver without increasing watch thickness.

Once installed, alerts, timers, and Gadgetbridge's **Find My Watch** trigger will automatically use the speaker and haptic motor.

## **6\. Troubleshooting**

| Symptom | Likely Cause | Fix |
| :---- | :---- | :---- |
| **Blank screen after flashing** | Side power switch is OFF, or Rev 1.1+ DIP switch is OFF. | Verify the Round Display's side switch is ON (check before sealing the case) and confirm the onboard backlight DIP switch (D6) is enabled. |
| **XIAO-SENSE drive won't appear** | Charge-only USB cable, or Reset button double-tap was too slow/fast. | Try a known data-capable USB-C cable and double-tap Reset briskly (like a mouse double-click). |
| **Battery % reads 0% or never changes** | Battery sense DIP switch is OFF, or battery is unplugged. | Verify the A0 / BAT DIP switch on the back of the Round Display is toggled ON. |
| **Notifications aren't arriving** | Missing Android permissions or aggressive battery optimization. | In Android Settings, disable battery optimization for Gadgetbridge and confirm Notification Access is enabled. |
| **Watch won't reconnect after walking away** | Auto-reconnect disabled or Companion Device pairing skipped. | Enable **Reconnect automatically** in Gadgetbridge Settings, or unpair and re-pair while accepting the Companion Device prompt. |
| **Watch gets warm immediately when plugging in battery** | **Reversed LiPo JST polarity.** | **Unplug immediately\!** Swap the red and black pins in the JST 1.25mm housing before reconnecting. |

