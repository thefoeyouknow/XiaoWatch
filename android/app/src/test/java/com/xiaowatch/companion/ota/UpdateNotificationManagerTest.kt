package com.xiaowatch.companion.ota

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class UpdateNotificationManagerTest {

    @Test
    fun notifiesWhenLatestIsNewerAndNeverNotified() {
        assertTrue(
            UpdateNotificationManager.shouldNotifyUpdate(
                latestVersion = "2.2.7",
                installedVersion = "2.2.6",
                lastNotifiedVersion = "",
                enabled = true
            )
        )
    }

    @Test
    fun deduplicatesAlreadyNotifiedVersion() {
        assertFalse(
            UpdateNotificationManager.shouldNotifyUpdate(
                latestVersion = "2.2.7",
                installedVersion = "2.2.6",
                lastNotifiedVersion = "2.2.7",
                enabled = true
            )
        )
    }

    @Test
    fun notifiesAgainWhenEvenNewerReleaseArrives() {
        assertTrue(
            UpdateNotificationManager.shouldNotifyUpdate(
                latestVersion = "2.2.8",
                installedVersion = "2.2.6",
                lastNotifiedVersion = "2.2.7",
                enabled = true
            )
        )
    }

    @Test
    fun suppressesWhenUpToDateOrOlder() {
        assertFalse(
            UpdateNotificationManager.shouldNotifyUpdate(
                latestVersion = "2.2.7",
                installedVersion = "2.2.7",
                lastNotifiedVersion = "",
                enabled = true
            )
        )
        assertFalse(
            UpdateNotificationManager.shouldNotifyUpdate(
                latestVersion = "2.2.6",
                installedVersion = "2.2.7",
                lastNotifiedVersion = "",
                enabled = true
            )
        )
    }

    @Test
    fun respectsDisabledToggleAndBlankVersions() {
        assertFalse(
            UpdateNotificationManager.shouldNotifyUpdate(
                latestVersion = "2.2.7",
                installedVersion = "2.2.6",
                lastNotifiedVersion = "",
                enabled = false
            )
        )
        assertFalse(
            UpdateNotificationManager.shouldNotifyUpdate(
                latestVersion = "2.2.7",
                installedVersion = "",
                lastNotifiedVersion = "",
                enabled = true
            )
        )
    }
}
