# Bambu Studio Print Configs — XiaoWatch HR (Bambu Lab P1S / 0.4 mm Nozzle)

These JSON presets are tuned specifically for the **XiaoWatch HR** curved-horn case (`xiaowatch_case_hr.stl`) and single-piece centered MAX30102 optical pod back cover (`xiaowatch_back_hr_pod.stl`), or the combined build plate (`xiaowatch_case_AI.3mf`).

## How to Import into Bambu Studio
1. Open **Bambu Studio** and select **`Bambu Lab P1S 0.4 nozzle`** as your printer.
2. Go to **File → Import → Import Configs...**
3. Select the JSON file(s) for your material:
   - **PETG:** `XiaoWatch_HR_P1S_PETG_Process.json` + `XiaoWatch_HR_P1S_PETG_Filament.json`
   - **ABS:** `XiaoWatch_HR_P1S_ABS_Process.json` + `XiaoWatch_HR_P1S_ABS_Filament.json`
4. Pick the imported preset under **User Presets** in both the **Filament** and **Process** dropdowns, then load `xiaowatch_case_hr.stl` + `xiaowatch_back_hr_pod.stl` (already exported in print orientation!).

## Why These Settings Matter for XiaoWatch HR
- **Exact `0.40 mm` LDO Skin (`0.16 mm` first layer + `0.12 mm` layers):** Slices the `0.40 mm` MAX30102 LDO protective wall as an exact **3 solid layers** (`0.16 + 0.12 + 0.12 = 0.40 mm`) while making the curved-horn lugs, 2-stage bezel, and 3-stage optical pod look nearly injection-molded.
- **4 Walls + Arachne + Precise Outer Wall:** Makes the `2.20 mm` case wall, `3.40 mm` curved lug tips, and `Ø5.00 mm` M2 screw bosses 100% solid perimeter loops while holding the tight **`43.50 mm` glass bore** (`+0.075 mm/side` around the `43.35 mm` display glass) and **`15.96 × 20.86 mm` MAX30102 drop-in pocket**.
- **Build-Plate-Only Tree Supports (`32°` threshold):** Leaves the flat-heeled curved-horn lugs, optical window, USB-C cutout, and M2 screw holes **100% support-free**, supporting only the flat underside of the internal PCB locating shelf (case) and the shallow `1.55 mm` outer back-flange ring (back cover). The wrist-facing optical pod face prints directly on the PEI plate for maximum skin comfort.
- **PETG Low-Gloss Tuning (`245 °C`, `80 mm/s` outer wall, aux fan OFF):** Reduces surface sheen on Bambu Grey PETG without sacrificing layer strength, with a generous `0.20 mm` support Z-gap so PETG tree supports snap off cleanly. *(If using Bambu PETG HF instead of PETG Basic, change `inherits` or drop nozzle temp by ~5 °C.)*
- **ABS Shrinkage & Warp Control (`filament_shrink = 99.5%`, `5 mm` brim, `100 °C` bed, aux fan OFF):** Compensates for ABS's `~0.5%` cooling shrinkage so the `43.50 mm` glass bore and `15.96 × 20.86 mm` sensor pocket still fit cleanly without cracking the glass. **Pre-heat the enclosed P1S chamber** at `100 °C` bed for ~10–15 minutes with the door closed before starting the ABS print, and let the bed cool to `< 45 °C` before removing the parts.
