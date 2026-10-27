# Pedometer Mode Implementation - Stability & Power Analysis

**Date:** December 31, 2025  
**Status:** ⚠️ CRITICAL ISSUES FOUND

---

## Executive Summary

The pedometer implementation has **3 critical issues** that will cause:
1. **Compilation failure** - Undefined register constants
2. **Potential I2C freezes** during sleep transitions
3. **Uncertain power savings** due to incorrect register usage

---

## Issue #1: Register Definition Mismatch

### Problem
Using `LSM6DS3_ACC_GYRO_TAP_CFG0` which **does not exist** in Seeed library.

**Library Check Results:**
```
✅ EXISTS:
  - LSM6DS3_ACC_GYRO_CTRL1_XL     (0x10)
  - LSM6DS3_ACC_GYRO_CTRL7_G      (0x16)
  - LSM6DS3_ACC_GYRO_CTRL10_C     (0x19)
  - LSM6DS3_ACC_GYRO_INT1_CTRL    (0x0D)
  - LSM6DS3_ACC_GYRO_STEP_COUNTER_L (0x4B)
  - LSM6DS3_ACC_GYRO_STEP_COUNTER_H (0x4C)

❌ MISSING:
  - LSM6DS3_ACC_GYRO_TAP_CFG0     (referenced, doesn't exist)
  - Library has TAP_CFG1 (0x58), not TAP_CFG0
```

### Impact
**CRITICAL** - Code will not compile. Undefined reference errors.

### Root Cause
LSM6DS3 datasheet has a register at 0x56 for pedometer control, but Seeed library:
- Doesn't define it by that name
- May not provide direct register manipulation for pedometer
- Library might abstract pedometer functionality differently

---

## Issue #2: I2C Stability During Sleep Transition

### Critical Path Analysis

**Entering Sleep:**
```cpp
enable_pedometer_mode() {
  writeRegister(0x10, 0x00)     // Disable accel - 5-50ms I2C
  delay(10)
  writeRegister(0x16, 0x00)     // Disable gyro - 5-50ms I2C  
  delay(10)
  readRegister(0x56)            // ❌ REGISTER DOESN'T EXIST
  writeRegister(0x56, ...)      // ❌ Will fail or write to wrong register
  ...5 more I2C operations
  // Total: ~200-300ms blocking I2C operations
}
```

**Why This Is Dangerous:**
1. **Multiple consecutive I2C writes in quick succession** - If I2C bus is slow/noisy, could cause timeouts
2. **Sleep happens in main loop** - 300ms of blocking during sleep entry could miss critical events
3. **Watchdog still running** - 10-second timeout could catch this, but it's cutting it close
4. **No error checking** - If any I2C operation fails silently, IMU state becomes unknown

### Worst-Case Scenario
1. User triggers sleep
2. `enable_pedometer_mode()` called with 5 I2C operations
3. 3rd operation (TAP_CFG0) fails to find register
4. Write goes to wrong address (0x56 might control something else)
5. IMU in unknown state - accelerometer disabled but pedometer not enabled
6. No steps counted during sleep
7. Next wake-up tries `disable_pedometer_mode()` with same issues

### Impact
**HIGH** - Potential I2C bus corruption, silent failure modes, unpredictable IMU behavior.

---

## Issue #3: Power Consumption Validation

### Claim
"Hardware pedometer runs at ultra-low power"

### Reality Check
The implementation:
- ✅ Disables accelerometer (current saving: ~3-5mA)
- ✅ Disables gyroscope (current saving: ~2-3mA)
- ❓ Enables pedometer - **Actual power savings unknown**

### Key Questions
1. Does disabling accel/gyro fully power them down, or just put them in low-power mode?
2. What's the actual power consumption of LSM6DS3 hardware pedometer?
3. Are we enabling the lowest power output datarate?

### Missing From Code
```cpp
// NOT CONFIGURED:
- CTRL1_XL should be set to 0x00 (disable) - ✅ Done
- CTRL2_G for gyroscope datarate - ❌ Not configured before disabling
- CTRL8_XL low-power options - ❌ Not used
- Pedometer sampling rate configuration - ❌ Not found
```

### Impact
**MEDIUM** - We might achieve ~5-8mA savings, or might save nothing if accel/gyro go to standby instead of power-down.

---

## Issue #4: Wake-Up Transition Symmetry

### Problem
`enable_pedometer_mode()` and `disable_pedometer_mode()` are not properly symmetric:

```cpp
Enable:
  1. Disable accel (0x00)
  2. Disable gyro (0x00)
  3. TAP_CFG0 &= ~0x40  ❌ WRONG REGISTER
  4. CTRL10_C |= 0x04
  5. INT1_CTRL |= 0x80

Disable:
  1. TAP_CFG0 |= 0x40   ❌ WRONG REGISTER (opposite direction!)
  2. Re-enable accel (0x20)
  3. Re-enable gyro (0x20)
```

### Issue
- They don't disable the same things they enable
- CTRL10_C and INT1_CTRL modifications are **never undone**
- This leaves persistent state changes in IMU

### Impact
**HIGH** - Wake-up loop will have cumulative configuration changes, eventually corrupting IMU state.

---

## Stability Test Results (Simulated)

### Test 1: Registration Check ❌ FAIL
```
Compile Test: FAIL - LSM6DS3_ACC_GYRO_TAP_CFG0 undefined
```

### Test 2: I2C Timing ⚠️ WARNING
```
Worst case I2C ops: 6 writes + 2 reads × 50ms = 400ms
Main loop runs at 50ms = will miss 8 cycles
Watchdog timeout: 10s (ok, but close)
Touch input: Unresponsive for 400ms during sleep enter/exit
```

### Test 3: Power Measurement Uncertainty ❌ UNTESTABLE
```
Can't verify actual power savings without:
1. Hardware ammeter on VBAT
2. Logic analyzer on I2C
3. Actual pedometer register definitions
```

---

## Recommended Fixes (Priority Order)

### 🔴 CRITICAL (Do Not Deploy)

**Option A: Use Datasheet Register Numbers Directly**
```cpp
#define LSM6DS3_TAP_CFG0  0x56  // Define missing register
#define LSM6DS3_PEDO_EN   0x40  // Pedometer enable bit

void enable_pedometer_mode() {
    uint8_t tap_cfg = myIMU.readRegister(0x56);
    tap_cfg |= 0x40;
    myIMU.writeRegister(0x56, tap_cfg);
    // ... rest
}
```

**Pros:** Direct datasheet implementation  
**Cons:** Bypasses library safety, potential register corruption

**Option B: Research LSM6DS3 Seeed Library API**
```cpp
// Check if library has pedometer functions:
// myIMU.enablePedometer();
// myIMU.disablePedometer();
// myIMU.readStepCounter();
```

**Pros:** Type-safe, library-supported  
**Cons:** Might not exist in this library version

**Option C: Skip Pedometer, Reduce I2C Load Instead**
```cpp
// During sleep, skip check_imu() entirely (already done)
// This alone saves most power
// No risky register manipulations
```

**Pros:** Safest, least risk  
**Cons:** Misses pedometer advantage (not major)

### 🟡 HIGH (Before Production)

1. **Add I2C error checking:**
   ```cpp
   bool result = myIMU.writeRegister(...);
   if (!result) {
       Serial.println("[ERROR] IMU register write failed");
       // Fallback or retry logic
   }
   ```

2. **Make transitions symmetric:**
   ```cpp
   // Exactly undo everything enable_pedometer_mode did
   ```

3. **Add timeout protection:**
   ```cpp
   unsigned long timeout = millis();
   while (I2C_BUSY && millis() - timeout < 100) {
       delay(1);  // Don't block main loop for >100ms
   }
   ```

### 🟢 MEDIUM (Next Session)

1. **Power measurement** with actual ammeter during sleep
2. **Pedometer accuracy** test - count steps manually vs hardware
3. **Long-term stability** - 24hr continuous sleep/wake cycles

---

## Recommended Action

**STOP DEPLOYMENT** - Do not upload this code to device.

**Choose one:**
1. **Safest:** Deploy Option C (skip pedometer, keep check_imu() early-return)
2. **Medium Risk:** Deploy Option B (research actual library API)
3. **High Risk:** Deploy Option A (raw register access)

I recommend **Option C** for now - the power savings from skipping software step detection during sleep is already substantial, and it's 100% safe.

---

## Fire Test Summary

**Code Status:** 🔴 **NOT READY FOR DEPLOYMENT**

**Freeze-Up Risk:** HIGH  
- ❌ Undefined registers
- ⚠️ 300-400ms I2C blocking during transitions
- ❌ No error handling on I2C failures

**Power Savings:** UNCERTAIN  
- ? Unknown actual pedometer power consumption
- ? Accel/gyro might not fully power down

**Recommendation:** Revert pedometer mode implementation, keep simple early-return from check_imu().
