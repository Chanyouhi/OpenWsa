#!/usr/bin/env bash
set -euo pipefail

TOOLCHAIN="/mnt/f/OpenWsaBuild/toolchain/android-35"
FW_RES="$TOOLCHAIN/framework-res.apk"
FW_STUBS="$TOOLCHAIN/framework_api35_stubs.jar"
R8_JAR="/root/wsa_work/r8.jar"
KEYSTORE="/mnt/f/OpenWsaBuild/a15/keys/openwsa_platform.jks"

WORK="/mnt/f/OpenWsaBuild/tmp_m3a_build"
rm -rf "$WORK"
mkdir -p "$WORK"/{sys_srv,notif,rros,out,mnt_sys,mnt_sext,mnt_vnd}
trap 'umount "$WORK/mnt_sys" 2>/dev/null || true; umount "$WORK/mnt_sext" 2>/dev/null || true; umount "$WORK/mnt_vnd" 2>/dev/null || true; rm -rf "$WORK"' EXIT

echo "=== [1/4] Build openwsa-system_server.jar ==="
SYS_SRC="/mnt/d/WSABuilds/OpenWsaSettings/guest/framework/openwsa_system_server"
mkdir -p "$WORK/sys_srv/stub_cls" "$WORK/sys_srv/cls" "$WORK/sys_srv/dex"
javac -source 11 -target 11 -Xlint:-options -cp "$FW_STUBS" -d "$WORK/sys_srv/stub_cls" \
  $(find "$SYS_SRC/stubs" -name '*.java')
javac -source 11 -target 11 -Xlint:-options -cp "$FW_STUBS:$WORK/sys_srv/stub_cls" -d "$WORK/sys_srv/cls" \
  $(find "$SYS_SRC/src" -name '*.java')
java -cp "$R8_JAR" com.android.tools.r8.D8 --release --min-api 35 \
  --lib "$FW_STUBS" --lib "$WORK/sys_srv/stub_cls" \
  --output "$WORK/sys_srv/dex" $(find "$WORK/sys_srv/cls" -name '*.class')
python3 - "$WORK/sys_srv/dex/classes.dex" "$WORK/out/openwsa-system_server.jar" << 'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[2], 'w', zipfile.ZIP_STORED) as zf:
    zf.write(sys.argv[1], 'classes.dex')
PY
ls -la "$WORK/out/openwsa-system_server.jar"

echo "=== [2/4] Build openwsa-notifications.jar ==="
NOTIF_SRC="/mnt/d/WSABuilds/OpenWsaSettings/guest/framework/openwsa_notifications"
mkdir -p "$WORK/notif/cls" "$WORK/notif/dex"
javac -source 11 -target 11 -Xlint:-options -cp "$FW_STUBS" -d "$WORK/notif/cls" \
  $(find "$NOTIF_SRC/src" -name '*.java')
java -cp "$R8_JAR" com.android.tools.r8.D8 --release --min-api 35 \
  --lib "$FW_STUBS" --output "$WORK/notif/dex" $(find "$WORK/notif/cls" -name '*.class')
python3 - "$WORK/notif/dex/classes.dex" "$WORK/out/openwsa-notifications.jar" << 'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[2], 'w', zipfile.ZIP_STORED) as zf:
    zf.write(sys.argv[1], 'classes.dex')
PY
ls -la "$WORK/out/openwsa-notifications.jar"

echo "=== [3/4] Build 7 clean-room OpenWSA RRO Overlay APKs ==="
build_rro() {
  local name="$1"
  local dir="$WORK/rros/$name"
  mkdir -p "$dir/flat"
  aapt2 compile --dir "$dir/res" -o "$dir/flat/res.zip"
  aapt2 link -I "$FW_RES" \
    --manifest "$dir/AndroidManifest.xml" \
    --min-sdk-version 35 --target-sdk-version 35 \
    --auto-add-overlay \
    -o "$dir/unaligned.apk" "$dir/flat/res.zip"
  zipalign -p -f 4 "$dir/unaligned.apk" "$dir/aligned.apk"
  apksigner sign --ks "$KEYSTORE" --ks-pass pass:openwsa --key-pass pass:openwsa \
    --ks-key-alias openwsa_platform --v1-signing-enabled true --v2-signing-enabled true --v3-signing-enabled true \
    --out "$WORK/out/$name.apk" "$dir/aligned.apk"
  echo "  built $name.apk ($(stat -c%s "$WORK/out/$name.apk") bytes)"
}

# 3a. OpenWsaDocumentsUIOverlay (system_ext/overlay)
D="$WORK/rros/OpenWsaDocumentsUIOverlay"
mkdir -p "$D/res/xml"
cat > "$D/AndroidManifest.xml" << 'EOF'
<manifest xmlns:android="http://schemas.android.com/apk/res/android"
    package="org.openwsa.overlay.documentsui"
    android:versionCode="35" android:versionName="15">
    <application android:hasCode="false" />
    <overlay android:targetPackage="com.google.android.documentsui"
        android:targetName="DocumentsUICustomization"
        android:isStatic="true"
        android:resourcesMap="@xml/overlays" />
</manifest>
EOF
cat > "$D/res/xml/overlays.xml" << 'EOF'
<overlay>
    <item target="string/default_root_uri" value="content://com.android.externalstorage.documents/root/primary" />
</overlay>
EOF
build_rro OpenWsaDocumentsUIOverlay

# 3b. OpenWsaNetworkStackOverlay (system_ext/overlay)
D="$WORK/rros/OpenWsaNetworkStackOverlay"
mkdir -p "$D/res/xml"
cat > "$D/AndroidManifest.xml" << 'EOF'
<manifest xmlns:android="http://schemas.android.com/apk/res/android"
    package="org.openwsa.overlay.networkstack"
    android:versionCode="35" android:versionName="15">
    <application android:hasCode="false" />
    <overlay android:targetPackage="com.google.android.networkstack"
        android:targetName="NetworkStackConfig"
        android:isStatic="true"
        android:resourcesMap="@xml/overlays" />
</manifest>
EOF
cat > "$D/res/xml/overlays.xml" << 'EOF'
<overlay>
    <item target="string/config_captive_portal_http_url" value="http://connect.rom.miui.com/generate_204" />
    <item target="string/config_captive_portal_https_url" value="https://connect.rom.miui.com/generate_204" />
</overlay>
EOF
build_rro OpenWsaNetworkStackOverlay

# 3c. OpenWsaSettingsProviderOverlay (vendor/overlay)
D="$WORK/rros/OpenWsaSettingsProviderOverlay"
mkdir -p "$D/res/values"
cat > "$D/AndroidManifest.xml" << 'EOF'
<manifest xmlns:android="http://schemas.android.com/apk/res/android"
    package="org.openwsa.overlay.settingsprovider"
    android:versionCode="1" android:versionName="1.0">
    <application android:hasCode="false" />
    <overlay android:targetPackage="com.android.providers.settings"
        android:isStatic="true" android:priority="0" />
</manifest>
EOF
cat > "$D/res/values/defaults.xml" << 'EOF'
<resources>
    <bool name="def_bluetooth_on">false</bool>
    <bool name="def_charging_sounds_enabled">false</bool>
    <bool name="def_charging_vibration_enabled">false</bool>
    <bool name="def_device_provisioned">true</bool>
    <bool name="def_dim_screen">false</bool>
    <bool name="def_dtmf_tones_enabled">false</bool>
    <bool name="def_haptic_feedback">false</bool>
    <bool name="def_lockscreen_disabled">true</bool>
    <bool name="def_mount_play_notification_snd">false</bool>
    <bool name="def_mount_ums_notify_enabled">false</bool>
    <bool name="def_mount_ums_prompt">false</bool>
    <bool name="def_networks_available_notification_on">false</bool>
    <bool name="def_notification_bubbles">false</bool>
    <bool name="def_notification_pulse">false</bool>
    <bool name="def_show_ime_with_hard_keyboard">true</bool>
    <bool name="def_sound_effects_enabled">false</bool>
    <bool name="def_user_setup_complete">true</bool>
    <bool name="def_vibrate_in_silent">false</bool>
    <bool name="def_wifi_on">true</bool>
    <integer name="def_dock_audio_media_enabled">0</integer>
    <integer name="def_lockscreen_sounds_enabled">0</integer>
    <integer name="def_power_sounds_enabled">0</integer>
    <integer name="def_screen_off_timeout">30000</integer>
</resources>
EOF
build_rro OpenWsaSettingsProviderOverlay

# 3d. OpenWsaPackageInstallerOverlay (vendor/overlay)
D="$WORK/rros/OpenWsaPackageInstallerOverlay"
mkdir -p "$D/res/values" "$D/res/values-zh-rCN"
cat > "$D/AndroidManifest.xml" << 'EOF'
<manifest xmlns:android="http://schemas.android.com/apk/res/android"
    package="org.openwsa.overlay.packageinstaller"
    android:versionCode="1" android:versionName="1.0">
    <application android:hasCode="false" />
    <overlay android:targetPackage="com.android.packageinstaller"
        android:isStatic="true" android:priority="0" />
</manifest>
EOF
cat > "$D/res/values/strings.xml" << 'EOF'
<resources>
    <string name="anonymous_source_warning">Your device and personal data are more vulnerable to attack by unknown apps. By installing this app, you agree that you are responsible for any damage to your device or loss of data that may result from its use.</string>
    <string name="install_failed_incompatible">App not installed as app isn\'t compatible with your device.</string>
    <string name="install_failed_msg">%1$s couldn\'t be installed on your device.</string>
    <string name="untrusted_external_source_warning">For your security, your device currently isn\'t allowed to install unknown apps from this source.</string>
    <style name="Theme.AlertDialogActivity" parent="@android:style/Theme.DeviceDefault.Light.Dialog.Alert" />
    <style name="Theme.AlertDialogActivity.NoActionBar" parent="@android:style/Theme.DeviceDefault.Light.Dialog.Alert">
        <item name="android:windowNoTitle">true</item>
        <item name="android:windowActionBar">false</item>
    </style>
    <style name="Theme.AlertDialogActivity.NoAnimation" parent="Theme.AlertDialogActivity.NoActionBar">
        <item name="android:windowAnimationStyle">@null</item>
    </style>
</resources>
EOF
cat > "$D/res/values-zh-rCN/strings.xml" << 'EOF'
<resources>
    <string name="anonymous_source_warning">设备和个人数据更易受到未知应用的攻击。通过安装此应用，即表示您同意自行承担因使用该应用可能造成的设备损坏或数据丢失责任。</string>
    <string name="install_failed_incompatible">应用未安装，因为该应用与当前设备不兼容。</string>
    <string name="install_failed_msg">无法在设备上安装 %1$s。</string>
    <string name="untrusted_external_source_warning">出于安全考虑，当前不允许从此来源安装未知应用。</string>
</resources>
EOF
build_rro OpenWsaPackageInstallerOverlay

# 3e. OpenWsaSystemUIOverlay (vendor/overlay)
D="$WORK/rros/OpenWsaSystemUIOverlay"
mkdir -p "$D/res/values" "$D/res/values-zh-rCN"
cat > "$D/AndroidManifest.xml" << 'EOF'
<manifest xmlns:android="http://schemas.android.com/apk/res/android"
    package="org.openwsa.overlay.systemui"
    android:versionCode="1" android:versionName="1.0">
    <application android:hasCode="false" />
    <overlay android:targetPackage="com.android.systemui"
        android:isStatic="true" android:priority="0" />
</manifest>
EOF
cat > "$D/res/values/config.xml" << 'EOF'
<resources>
    <color name="compat_controls_background">#ff2e3133</color>
    <color name="compat_controls_text">#fff0f0f3</color>
    <dimen name="pip_corner_radius">0dp</dimen>
    <string name="got_it">OK</string>
    <string name="restart_button_description">This app does not support resize. Tap refresh to attempt anyway.</string>
</resources>
EOF
cat > "$D/res/values-zh-rCN/config.xml" << 'EOF'
<resources>
    <string name="got_it">确定</string>
    <string name="restart_button_description">此应用不支持调整大小，点击刷新可尝试重新适配。</string>
</resources>
EOF
build_rro OpenWsaSystemUIOverlay

# 3f. OpenWsaFrameworkOverlay (vendor/overlay)
D="$WORK/rros/OpenWsaFrameworkOverlay"
mkdir -p "$D/res/values" "$D/res/values-zh-rCN" "$D/res/anim" "$D/res/xml"
cat > "$D/AndroidManifest.xml" << 'EOF'
<manifest xmlns:android="http://schemas.android.com/apk/res/android"
    package="org.openwsa.overlay.framework"
    android:versionCode="1" android:versionName="1.0">
    <application android:hasCode="false" />
    <overlay android:targetPackage="android"
        android:isStatic="true" android:priority="0" />
</manifest>
EOF
for anim in \
  cross_profile_apps_thumbnail_enter launch_task_behind_source launch_task_behind_target \
  rotation_animation_enter rotation_animation_jump_exit rotation_animation_xfade_exit \
  screen_rotate_0_enter screen_rotate_0_exit screen_rotate_180_enter screen_rotate_180_exit \
  screen_rotate_180_frame screen_rotate_alpha screen_rotate_finish_enter screen_rotate_finish_exit \
  screen_rotate_finish_frame screen_rotate_minus_90_enter screen_rotate_minus_90_exit \
  screen_rotate_plus_90_enter screen_rotate_plus_90_exit screen_rotate_start_enter \
  screen_rotate_start_exit screen_rotate_start_frame task_close_enter task_close_exit \
  task_fragment_close_enter task_fragment_close_exit task_fragment_open_enter task_fragment_open_exit \
  task_open_enter task_open_enter_cross_profile_apps task_open_exit window_move_from_decor; do
  echo '<set xmlns:android="http://schemas.android.com/apk/res/android"/>' > "$D/res/anim/$anim.xml"
done
cat > "$D/res/xml/power_profile.xml" << 'EOF'
<?xml version="1.0" encoding="utf-8"?>
<device name="Android">
    <item name="none">0</item>
    <item name="screen.on">0.1</item>
    <item name="screen.full">0.1</item>
    <item name="bluetooth.active">0.1</item>
    <item name="bluetooth.on">0.1</item>
    <item name="wifi.on">0.1</item>
    <item name="wifi.active">0.1</item>
    <item name="wifi.scan">0.1</item>
    <item name="dsp.audio">0.1</item>
    <item name="dsp.video">0.1</item>
    <item name="camera.flashlight">0.1</item>
    <item name="camera.avg">0.1</item>
    <item name="radio.active">0.1</item>
    <item name="radio.scanning">0.1</item>
    <item name="gps.on">0.1</item>
    <array name="radio.on"><value>0.2</value><value>0.1</value></array>
    <array name="cpu.speeds"><value>400000</value></array>
    <item name="cpu.idle">0.1</item>
    <array name="cpu.active"><value>0.1</value></array>
    <item name="battery.capacity">1000</item>
    <array name="wifi.batchedscan"><value>.0002</value><value>.002</value><value>.02</value><value>.2</value><value>2</value></array>
</device>
EOF
cat > "$D/res/values/config.xml" << 'EOF'
<resources>
    <string-array name="config_autoTimeSourcesPriority">
        <item>external</item>
    </string-array>
    <string-array name="config_deviceSpecificSystemServices">
        <item>com.microsoft.windows.service.WsaSystemService</item>
    </string-array>
    <string-array name="config_locationProviderPackageNames">
        <item>com.android.location.fused</item>
        <item>com.microsoft.windows.systemapp</item>
    </string-array>
    <string-array name="config_telephonyHardware" />

    <bool name="config_autoPowerModeWhileCharging">true</bool>
    <bool name="config_carrier_volte_tty_supported">false</bool>
    <bool name="config_checkWallpaperAtBoot">false</bool>
    <bool name="config_defaultRingtonePickerEnabled">false</bool>
    <bool name="config_disableTaskSnapshots">true</bool>
    <bool name="config_disableTransitionAnimation">false</bool>
    <bool name="config_dreamsActivatedOnDockByDefault">false</bool>
    <bool name="config_dreamsEnabledByDefault">false</bool>
    <bool name="config_dreamsSupported">false</bool>
    <bool name="config_enableAppWidgetService">true</bool>
    <bool name="config_enableAutoPowerModes">true</bool>
    <bool name="config_enableCarDockHomeLaunch">false</bool>
    <bool name="config_enableColorFade">false</bool>
    <bool name="config_enableNightMode">false</bool>
    <bool name="config_enableScreenshotChord">false</bool>
    <bool name="config_enableWallpaperService">false</bool>
    <bool name="config_freeformWindowManagement">true</bool>
    <bool name="config_handleVolumeKeysInWindowManager">true</bool>
    <bool name="config_hasRecents">false</bool>
    <bool name="config_isCameraCompatControlForStretchedIssuesEnabled">false</bool>
    <bool name="config_isWindowManagerCameraCompatTreatmentEnabled">false</bool>
    <bool name="config_navBarCanMove">false</bool>
    <bool name="config_navBarNeedsScrim">false</bool>
    <bool name="config_permissionsIndividuallyControlled">true</bool>
    <bool name="config_quickSettingsSupported">false</bool>
    <bool name="config_safe_media_volume_enabled">false</bool>
    <bool name="config_showDefaultAssistant">false</bool>
    <bool name="config_showMenuShortcutsWhenKeyboardPresent">true</bool>
    <bool name="config_showNavigationBar">false</bool>
    <bool name="config_single_volume">true</bool>
    <bool name="config_sms_capable">false</bool>
    <bool name="config_strongAuthRequiredOnBoot">false</bool>
    <bool name="config_supportAutoRotation">false</bool>
    <bool name="config_supportsCamToggle">true</bool>
    <bool name="config_supportsMicToggle">true</bool>
    <bool name="config_supportsMultiWindow">true</bool>
    <bool name="config_supportsSplitScreenMultiWindow">false</bool>
    <bool name="config_usbChargingMessage">false</bool>
    <bool name="config_useFixedVolume">true</bool>
    <bool name="config_useSystemProvidedLauncherForSecondary">true</bool>
    <bool name="show_ongoing_ime_switcher">false</bool>

    <color name="config_letterboxBackgroundColor">#ff000000</color>
    <item name="config_letterboxVerticalPositionMultiplier" format="float" type="dimen">0.5</item>
    <dimen name="config_minScalingSpan">27mm</dimen>

    <integer name="config_externalHardKeyboardBehavior">1</integer>
    <integer name="config_largeScreenSmallestScreenWidthDp">600</integer>
    <integer name="config_letterboxBackgroundType">0</integer>
    <integer name="config_longPressOnPowerBehavior">0</integer>
    <integer name="config_respectsActivityMinWidthHeightMultiWindow">-1</integer>
    <integer name="config_screen_rotation_color_transition">0</integer>
    <integer name="config_screen_rotation_fade_in">0</integer>
    <integer name="config_screen_rotation_fade_in_delay">0</integer>
    <integer name="config_screen_rotation_fade_out">0</integer>
    <integer name="config_screen_rotation_total_180">0</integer>
    <integer name="config_screen_rotation_total_90">0</integer>
    <integer name="config_shortPressOnPowerBehavior">0</integer>
    <integer name="config_supportsNonResizableMultiWindow">1</integer>

    <string name="android_system_label">OpenWSA</string>
    <string name="config_customAdbPublicKeyConfirmationComponent">com.microsoft.windows.systemapp/com.microsoft.windows.debug.AdbPromptRedirector</string>
    <string name="config_customAdbWifiNetworkConfirmationComponent">com.microsoft.windows.systemapp/com.microsoft.windows.debug.AdbPromptRedirector</string>
    <string name="config_deviceSpecificDisplayAreaPolicyProvider">com.android.server.wm.WsaDisplayAreaPolicyProvider</string>
    <string name="config_secondaryHomePackage">com.microsoft.windows.homeapp</string>
</resources>
EOF
cat > "$D/res/values-zh-rCN/config.xml" << 'EOF'
<resources>
    <string name="android_system_label">OpenWSA</string>
</resources>
EOF
build_rro OpenWsaFrameworkOverlay

echo "=== [4/4] Deploy M3A to system.vhdx, system_ext.vhdx, vendor.vhdx ==="

# 4a. system.vhdx (Problem B -> ZERO Microsoft!)
qemu-img convert -f vhdx -O raw "/mnt/d/WSABuilds/WSA/system.vhdx" "$WORK/system.img"
truncate -s +16M "$WORK/system.img"
e2fsck -f -p "$WORK/system.img" || true
resize2fs "$WORK/system.img"
mount -o loop,rw "$WORK/system.img" "$WORK/mnt_sys"

rm -f "$WORK/mnt_sys/system/framework/windows-system_server.jar"
cp "$WORK/out/openwsa-system_server.jar" "$WORK/mnt_sys/system/framework/openwsa-system_server.jar"
chmod 0644 "$WORK/mnt_sys/system/framework/openwsa-system_server.jar"
chown 0:0 "$WORK/mnt_sys/system/framework/openwsa-system_server.jar"
setfattr -n security.selinux -v "u:object_r:system_file:s0" "$WORK/mnt_sys/system/framework/openwsa-system_server.jar"

# Patch systemserverclasspath.pb (exact same 43-byte string length!)
python3 - "$WORK/mnt_sys/system/etc/classpaths/systemserverclasspath.pb" << 'PY'
import sys, pathlib
p = pathlib.Path(sys.argv[1])
b = p.read_bytes()
old = b"/system/framework/windows-system_server.jar"
new = b"/system/framework/openwsa-system_server.jar"
assert len(old) == len(new)
if old in b:
    p.write_bytes(b.replace(old, new))
    print("Patched systemserverclasspath.pb OK")
elif new in b:
    print("systemserverclasspath.pb already patched OK")
else:
    raise AssertionError("Neither old nor new system_server jar found in systemserverclasspath.pb")
PY

umount "$WORK/mnt_sys"
e2fsck -f -p "$WORK/system.img" || true
resize2fs -M "$WORK/system.img"
qemu-img convert -f raw -O vhdx -o subformat=dynamic "$WORK/system.img" "/mnt/d/WSABuilds/WSA/system.vhdx"
echo "  system.vhdx updated (ZERO Microsoft!)"

# 4b. system_ext.vhdx
qemu-img convert -f vhdx -O raw "/mnt/d/WSABuilds/WSA/system_ext.vhdx" "$WORK/sext.img"
truncate -s +16M "$WORK/sext.img"
e2fsck -f -p "$WORK/sext.img" || true
resize2fs "$WORK/sext.img"
mount -o loop,rw "$WORK/sext.img" "$WORK/mnt_sext"

rm -f "$WORK/mnt_sext/framework/com.microsoft.windows.pdk.notifications.jar" \
      "$WORK/mnt_sext/overlay/DocumentsUIOverlay.apk" \
      "$WORK/mnt_sext/overlay/NetworkStackOverlay.apk"

cp "$WORK/out/openwsa-notifications.jar" "$WORK/mnt_sext/framework/openwsa-notifications.jar"
chmod 0644 "$WORK/mnt_sext/framework/openwsa-notifications.jar"
chown 0:0 "$WORK/mnt_sext/framework/openwsa-notifications.jar"
setfattr -n security.selinux -v "u:object_r:system_file:s0" "$WORK/mnt_sext/framework/openwsa-notifications.jar"

sed -i 's|/system_ext/framework/com.microsoft.windows.pdk.notifications.jar|/system_ext/framework/openwsa-notifications.jar|g' \
  "$WORK/mnt_sext/etc/permissions/com.microsoft.windows.pdk.notifications.xml"

for ov in OpenWsaDocumentsUIOverlay OpenWsaNetworkStackOverlay; do
  cp "$WORK/out/$ov.apk" "$WORK/mnt_sext/overlay/$ov.apk"
  chmod 0644 "$WORK/mnt_sext/overlay/$ov.apk"
  chown 0:0 "$WORK/mnt_sext/overlay/$ov.apk"
  setfattr -n security.selinux -v "u:object_r:system_file:s0" "$WORK/mnt_sext/overlay/$ov.apk"
done

cat > "$WORK/mnt_sext/overlay/config/config.xml" << 'EOF'
<?xml version="1.0" encoding="utf-8"?>
<config>
    <overlay package="org.openwsa.overlay.networkstack" mutable="false" enabled="true" />
    <overlay package="org.openwsa.overlay.documentsui" mutable="false" enabled="true" />
</config>
EOF
chmod 0644 "$WORK/mnt_sext/overlay/config/config.xml"
chown 0:0 "$WORK/mnt_sext/overlay/config/config.xml"
setfattr -n security.selinux -v "u:object_r:system_file:s0" "$WORK/mnt_sext/overlay/config/config.xml"

umount "$WORK/mnt_sext"
e2fsck -f -p "$WORK/sext.img" || true
resize2fs -M "$WORK/sext.img"
qemu-img convert -f raw -O vhdx -o subformat=dynamic "$WORK/sext.img" "/mnt/d/WSABuilds/WSA/system_ext.vhdx"
echo "  system_ext.vhdx updated"

# 4c. vendor.vhdx
qemu-img convert -f vhdx -O raw "/mnt/d/WSABuilds/WSA/vendor.vhdx" "$WORK/vnd.img"
truncate -s +16M "$WORK/vnd.img"
e2fsck -f -p "$WORK/vnd.img" || true
resize2fs "$WORK/vnd.img"
mount -o loop,rw "$WORK/vnd.img" "$WORK/mnt_vnd"

rm -f "$WORK/mnt_vnd/overlay/PackageInstaller__auto_generated_rro_vendor.apk" \
      "$WORK/mnt_vnd/overlay/SettingsProvider__auto_generated_rro_vendor.apk" \
      "$WORK/mnt_vnd/overlay/SystemUIApp__auto_generated_rro_vendor.apk" \
      "$WORK/mnt_vnd/overlay/UserApp__auto_generated_rro_vendor.apk" \
      "$WORK/mnt_vnd/overlay/framework-res__auto_generated_rro_vendor.apk"

for ov in OpenWsaFrameworkOverlay OpenWsaSettingsProviderOverlay OpenWsaSystemUIOverlay OpenWsaPackageInstallerOverlay; do
  cp "$WORK/out/$ov.apk" "$WORK/mnt_vnd/overlay/$ov.apk"
  chmod 0644 "$WORK/mnt_vnd/overlay/$ov.apk"
  chown 0:0 "$WORK/mnt_vnd/overlay/$ov.apk"
  setfattr -n security.selinux -v "u:object_r:vendor_overlay_file:s0" "$WORK/mnt_vnd/overlay/$ov.apk"
done

umount "$WORK/mnt_vnd"
e2fsck -f -p "$WORK/vnd.img" || true
resize2fs -M "$WORK/vnd.img"
qemu-img convert -f raw -O vhdx -o subformat=dynamic "$WORK/vnd.img" "/mnt/d/WSABuilds/WSA/vendor.vhdx"
echo "  vendor.vhdx updated"
echo "M3A_ALL_DONE"
