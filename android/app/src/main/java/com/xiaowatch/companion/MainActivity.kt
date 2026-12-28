package com.xiaowatch.companion

import android.Manifest
import android.companion.AssociationRequest
import android.companion.BluetoothLeDeviceFilter
import android.companion.CompanionDeviceManager
import android.content.Context
import android.content.Intent
import android.content.IntentSender
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import android.os.ParcelUuid
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.IntentSenderRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.DirectionsWalk
import androidx.compose.material.icons.automirrored.rounded.HelpOutline
import androidx.compose.material.icons.rounded.Notifications
import androidx.compose.material.icons.rounded.Terminal
import androidx.compose.material.icons.rounded.Tune
import androidx.compose.material.icons.rounded.Watch
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBar
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.core.content.ContextCompat
import androidx.navigation.compose.NavHost
import androidx.navigation.compose.composable
import androidx.navigation.compose.currentBackStackEntryAsState
import androidx.navigation.compose.rememberNavController
import com.xiaowatch.companion.ota.UpdateNotificationManager
import com.xiaowatch.companion.protocol.WatchProtocol
import kotlinx.coroutines.flow.MutableStateFlow
import com.xiaowatch.companion.ui.AlertsScreen
import com.xiaowatch.companion.ui.ConsoleScreen
import com.xiaowatch.companion.ui.ControlsScreen
import com.xiaowatch.companion.ui.DashboardScreen
import com.xiaowatch.companion.ui.GuideScreen
import com.xiaowatch.companion.ui.HealthScreen
import com.xiaowatch.companion.ui.MainViewModel
import com.xiaowatch.companion.ui.OtaProgressModal
import com.xiaowatch.companion.ui.theme.XiaoColors
import com.xiaowatch.companion.ui.theme.XiaoWatchTheme

private const val ROUTE_GUIDE = "guide"

private enum class Dest(val route: String, val label: String, val icon: ImageVector) {
    Dashboard("dashboard", "Watch", Icons.Rounded.Watch),
    Health("health", "Health", Icons.AutoMirrored.Rounded.DirectionsWalk),
    Controls("controls", "Controls", Icons.Rounded.Tune),
    Alerts("alerts", "Alerts", Icons.Rounded.Notifications),
    Console("console", "Console", Icons.Rounded.Terminal)
}

class MainActivity : ComponentActivity() {

    private val vm: MainViewModel by viewModels()
    private val updateJumpNonce = MutableStateFlow(0)

    private val permissionsLauncher = registerForActivityResult(
        ActivityResultContracts.RequestMultiplePermissions()
    ) {
        vm.refreshCalendars()
    }

    private val companionPairLauncher = registerForActivityResult(
        ActivityResultContracts.StartIntentSenderForResult()
    ) { result ->
        if (result.resultCode == RESULT_OK) {
            val data = result.data ?: return@registerForActivityResult
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                val assoc = data.getParcelableExtra(
                    CompanionDeviceManager.EXTRA_ASSOCIATION,
                    android.companion.AssociationInfo::class.java
                )
                val device = assoc?.associatedDevice?.bleDevice?.device
                    ?: assoc?.associatedDevice?.bluetoothDevice
                val address = device?.address ?: assoc?.deviceMacAddress?.toString().orEmpty()
                if (address.isNotBlank()) {
                    val safeName = if (device != null && hasBleConnectPermission()) {
                        runCatching { device.name }.getOrNull().orEmpty()
                    } else assoc?.displayName?.toString().orEmpty()
                    vm.pairAndConnect(address, safeName.ifBlank { WatchProtocol.DEFAULT_DEVICE_NAME })
                }
            } else {
                @Suppress("DEPRECATION")
                val resultObj = data.getParcelableExtra<android.bluetooth.le.ScanResult>(
                    CompanionDeviceManager.EXTRA_DEVICE
                )
                val device = resultObj?.device
                if (device != null) {
                    val safeName = if (hasBleConnectPermission()) {
                        runCatching { device.name }.getOrNull().orEmpty()
                    } else ""
                    vm.pairAndConnect(device.address, safeName.ifBlank { WatchProtocol.DEFAULT_DEVICE_NAME })
                }
            }
        }
    }

    @OptIn(ExperimentalMaterial3Api::class)
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        handleDeepLinkIntent(intent)

        setContent {
            XiaoWatchTheme {
                val nav = rememberNavController()
                val backStack by nav.currentBackStackEntryAsState()
                val currentRoute = backStack?.destination?.route ?: Dest.Dashboard.route
                val liveState by vm.liveState.collectAsState()
                val otaState by vm.otaState.collectAsState()
                val jumpNonce by updateJumpNonce.collectAsState()
                val snackbarHostState = remember { SnackbarHostState() }
                val banner by vm.statusBanner.collectAsState()

                LaunchedEffect(jumpNonce) {
                    if (jumpNonce > 0) {
                        nav.navigate(Dest.Dashboard.route) {
                            popUpTo(Dest.Dashboard.route) { inclusive = false }
                            launchSingleTop = true
                        }
                        vm.checkAppUpdate()
                        vm.checkFirmwareUpdate()
                    }
                }

                LaunchedEffect(banner) {
                    if (banner.isNotBlank()) {
                        snackbarHostState.showSnackbar(banner)
                    }
                }

                Scaffold(
                    containerColor = XiaoColors.Background,
                    snackbarHost = { SnackbarHost(snackbarHostState) },
                    topBar = {
                        if (currentRoute != ROUTE_GUIDE) {
                            TopAppBar(
                                colors = TopAppBarDefaults.topAppBarColors(
                                    containerColor = XiaoColors.Background,
                                    titleContentColor = XiaoColors.TextPrimary
                                ),
                                title = {
                                    Row(
                                        verticalAlignment = Alignment.CenterVertically,
                                        horizontalArrangement = Arrangement.spacedBy(8.dp)
                                    ) {
                                        Text(
                                            text = "XIAOWATCH",
                                            fontWeight = FontWeight.Bold,
                                            fontSize = 15.sp,
                                            letterSpacing = 2.sp
                                        )
                                        Box(
                                            modifier = Modifier
                                                .size(8.dp)
                                                .clip(CircleShape)
                                                .background(if (liveState.isConnected) XiaoColors.Emerald else XiaoColors.Border)
                                        )
                                    }
                                },
                                actions = {
                                    IconButton(onClick = { nav.navigate(ROUTE_GUIDE) }) {
                                        Icon(
                                            imageVector = Icons.AutoMirrored.Rounded.HelpOutline,
                                            contentDescription = "User Guide",
                                            tint = XiaoColors.Cyan
                                        )
                                    }
                                }
                            )
                        }
                    },
                    bottomBar = {
                        if (currentRoute != ROUTE_GUIDE) {
                            NavigationBar(containerColor = XiaoColors.Surface) {
                                Dest.entries.forEach { d ->
                                    NavigationBarItem(
                                        selected = currentRoute == d.route,
                                        onClick = {
                                            if (currentRoute != d.route) {
                                                nav.navigate(d.route) {
                                                    popUpTo(Dest.Dashboard.route) { saveState = true }
                                                    launchSingleTop = true
                                                    restoreState = true
                                                }
                                            }
                                        },
                                        icon = { Icon(d.icon, contentDescription = d.label) },
                                        label = { Text(d.label) }
                                    )
                                }
                            }
                        }
                    }
                ) { padding ->
                    Box(
                        modifier = Modifier
                            .fillMaxSize()
                            .padding(padding)
                    ) {
                        NavHost(navController = nav, startDestination = Dest.Dashboard.route) {
                            composable(Dest.Dashboard.route) {
                                DashboardScreen(
                                    vm = vm,
                                    onRequestCompanionPair = { launchCompanionPairing() },
                                    onEnsureBlePermissions = { ensureBlePermissions() },
                                    onOpenGuide = { nav.navigate(ROUTE_GUIDE) }
                                )
                            }
                            composable(Dest.Health.route) { HealthScreen(vm) }
                            composable(Dest.Controls.route) { ControlsScreen(vm) }
                            composable(Dest.Alerts.route) {
                                AlertsScreen(
                                    vm = vm,
                                    onRequestRuntimePermissions = { requestAllPermissions() }
                                )
                            }
                            composable(Dest.Console.route) { ConsoleScreen(vm) }
                            composable(ROUTE_GUIDE) {
                                GuideScreen(onBack = { nav.popBackStack() })
                            }
                        }
                    }
                }

                if (otaState.overlayVisible) {
                    OtaProgressModal(
                        otaState = otaState,
                        fromVersion = liveState.xwVersion.ifBlank { otaState.installedVersion },
                        onCancel = { vm.abortOtaUpdate() },
                        onHide = { vm.dismissOtaOverlay() },
                        onDismissDone = { vm.dismissOtaOverlay() },
                        onRetry = {
                            otaState.latestRelease?.let { vm.startOtaUpdate(it) }
                        }
                    )
                }
            }
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        handleDeepLinkIntent(intent)
    }

    private fun handleDeepLinkIntent(intent: Intent?) {
        if (intent?.getBooleanExtra(UpdateNotificationManager.EXTRA_OPEN_DASHBOARD_UPDATES, false) == true) {
            intent.removeExtra(UpdateNotificationManager.EXTRA_OPEN_DASHBOARD_UPDATES)
            updateJumpNonce.value += 1
        }
    }

    override fun onResume() {
        super.onResume()
        vm.onAppResumed()
    }

    private fun hasBleConnectPermission(): Boolean =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            ContextCompat.checkSelfPermission(this, Manifest.permission.BLUETOOTH_CONNECT) == PackageManager.PERMISSION_GRANTED
        } else true

    private fun ensureBlePermissions(): Boolean {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            val missing = listOf(
                Manifest.permission.BLUETOOTH_SCAN,
                Manifest.permission.BLUETOOTH_CONNECT
            ).filter { ContextCompat.checkSelfPermission(this, it) != PackageManager.PERMISSION_GRANTED }
            if (missing.isNotEmpty()) {
                permissionsLauncher.launch(missing.toTypedArray())
                return false
            }
        }
        return true
    }

    private fun requestAllPermissions() {
        val perms = buildList {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                add(Manifest.permission.BLUETOOTH_SCAN)
                add(Manifest.permission.BLUETOOTH_CONNECT)
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                add(Manifest.permission.POST_NOTIFICATIONS)
            }
            add(Manifest.permission.ACCESS_COARSE_LOCATION)
            add(Manifest.permission.READ_CALENDAR)
            add(Manifest.permission.READ_PHONE_STATE)
            add(Manifest.permission.READ_CALL_LOG)
            add(Manifest.permission.READ_CONTACTS)
            add(Manifest.permission.ANSWER_PHONE_CALLS)
        }
        permissionsLauncher.launch(perms.toTypedArray())
    }

    private fun launchCompanionPairing() {
        if (!ensureBlePermissions()) return
        val cdm = getSystemService(Context.COMPANION_DEVICE_SERVICE) as? CompanionDeviceManager ?: return
        val filter = BluetoothLeDeviceFilter.Builder()
            .setScanFilter(
                android.bluetooth.le.ScanFilter.Builder()
                    .setServiceUuid(ParcelUuid(WatchProtocol.NUS_SERVICE_UUID))
                    .build()
            )
            .build()
        val request = AssociationRequest.Builder()
            .addDeviceFilter(filter)
            .setSingleDevice(false)
            .build()

        cdm.associate(
            request,
            object : CompanionDeviceManager.Callback() {
                @Deprecated("Deprecated in Java")
                override fun onDeviceFound(chooserLauncher: IntentSender) {
                    companionPairLauncher.launch(IntentSenderRequest.Builder(chooserLauncher).build())
                }

                override fun onAssociationPending(intentSender: IntentSender) {
                    companionPairLauncher.launch(IntentSenderRequest.Builder(intentSender).build())
                }

                override fun onFailure(error: CharSequence?) {
                    // User can fall back to direct BLE scan sheet
                }
            },
            null
        )
    }
}
