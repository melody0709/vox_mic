#include "adb_control_helpers.h"

#include <cstdio>

namespace {

int failures = 0;

void expect(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "FAILED: %s\n", message);
    ++failures;
}

} // namespace

int main() {
    using adb_helpers::SourceLiveness;
    using adb_helpers::deriveVoxMicServiceComponent;
    using adb_helpers::extractPackageName;
    using adb_helpers::hasAdbErrorOutput;
    using adb_helpers::isSafeShellToken;
    using adb_helpers::isServiceStartFailureOutput;
    using adb_helpers::parseSourceAliveOutput;

    expect(extractPackageName("com.voxmic.source/.MainActivity") == "com.voxmic.source",
           "extract package from MainActivity component");
    expect(extractPackageName("com.voxmic.source/.RecordService") == "com.voxmic.source",
           "extract package from RecordService component");
    expect(extractPackageName("fr.dzx.audiosource/.MainActivity") == "fr.dzx.audiosource",
           "extract package from third-party audiosource component");
    expect(extractPackageName("invalid_no_slash").empty(),
           "empty package for malformed component without slash");
    expect(extractPackageName("/.MainActivity").empty(),
           "empty package for leading slash");

    expect(deriveVoxMicServiceComponent("com.voxmic.source/.MainActivity") ==
           "com.voxmic.source/.RecordService",
           "derive RecordService from VoxMic MainActivity");
    expect(deriveVoxMicServiceComponent("com.voxmic.source/.RecordService") ==
           "com.voxmic.source/.RecordService",
           "derive RecordService from VoxMic RecordService");
    expect(deriveVoxMicServiceComponent("fr.dzx.audiosource/.MainActivity").empty(),
           "do not derive RecordService for third-party audiosource");
    expect(deriveVoxMicServiceComponent("").empty(),
           "empty service component for empty input");

    expect(isSafeShellToken("voxmicsource"), "accept normal socket token");
    expect(isSafeShellToken("com.voxmic.source"), "accept package name");
    expect(!isSafeShellToken(""), "reject empty token");
    expect(!isSafeShellToken("foo;rm -rf /"), "reject shell metacharacters");
    expect(!isSafeShellToken("foo bar"), "reject whitespace");

    expect(!hasAdbErrorOutput("Starting service: Intent { act=com.voxmic.source.RECORD }"),
           "normal start-foreground-service output has no ADB error");
    expect(hasAdbErrorOutput("error: device '42f159a4' not found"),
           "detect adb error prefix");
    expect(hasAdbErrorOutput("adb.exe: device '42f159a4' not found"),
           "detect device not found without error prefix");
    expect(hasAdbErrorOutput("adb.exe: device offline"),
           "detect offline device");
    expect(hasAdbErrorOutput("[TIMEOUT]"),
           "detect command timeout marker");

    expect(!isServiceStartFailureOutput("Starting service: Intent { cmp=com.voxmic.source/.RecordService }"),
           "successful foreground service start is not failure");
    expect(isServiceStartFailureOutput(""),
           "empty output must trigger failure/fallback");
    expect(isServiceStartFailureOutput("   \r\n "),
           "whitespace-only output must trigger failure/fallback");
    expect(isServiceStartFailureOutput(
               "SecurityException: Permission Denial: starting Intent { cmp=com.voxmic.source/.RecordService } not exported from uid 2000"),
           "old APK non-exported RecordService must trigger fallback");
    expect(isServiceStartFailureOutput("Not allowed to start service Intent"),
           "not allowed service output must trigger fallback");
    expect(isServiceStartFailureOutput("Unknown command: start-foreground-service"),
           "unknown command must trigger fallback");
    expect(isServiceStartFailureOutput("Error: Component class does not exist"),
           "missing component must trigger fallback");

    expect(parseSourceAliveOutput("ALIVE\n") == SourceLiveness::Alive,
           "parse ALIVE output");
    expect(parseSourceAliveOutput("DEAD\r\n") == SourceLiveness::Dead,
           "parse DEAD output");
    expect(parseSourceAliveOutput("Client:\r\n    VoxMic listener: ALIVE\r\nUNSUPPORTED\r\n") ==
               SourceLiveness::Alive, "service dump confirms the listener");
    expect(parseSourceAliveOutput("Client:\n    VoxMic listener: DEAD\nUNSUPPORTED\n") ==
               SourceLiveness::Dead, "service presence without listener is not readiness");
    expect(parseSourceAliveOutput("No services match: com.voxmic.source/.RecordService\nUNSUPPORTED\n") ==
               SourceLiveness::Dead, "a missing service must not enable an unverified forward");
    expect(parseSourceAliveOutput("UNSUPPORTED\r\n") == SourceLiveness::Unsupported,
           "legacy app with no listener probe is unverified");
    expect(parseSourceAliveOutput("DEADLINE not reached\n") == SourceLiveness::Unknown,
           "readiness markers must match a complete line");
    expect(parseSourceAliveOutput("ALIVE\n[CANCELLED]\n") == SourceLiveness::Unknown,
           "a cancelled command must not provide readiness evidence");
    expect(parseSourceAliveOutput("") == SourceLiveness::Unknown,
           "empty output is Unknown");
    expect(parseSourceAliveOutput("error: device offline\nDEAD\n") == SourceLiveness::Unknown,
           "ADB transport error must be Unknown rather than Dead");
    expect(parseSourceAliveOutput("adb.exe: device '42f159a4' not found\n") == SourceLiveness::Unknown,
           "device not found must be Unknown rather than Dead");

    using adb_helpers::isBridgeStalled;
    using adb_helpers::selectTargetDevice;
    const std::vector<std::string> multiDevices = {"83bcffef", "10.10.10.231:8888", "42f159a4"};
    expect(selectTargetDevice(multiDevices, "42f159a4") == "42f159a4",
           "select pinned preferred device when present");
    expect(selectTargetDevice({"83bcffef", "10.10.10.231:8888"}, "42f159a4").empty(),
           "never silently hijack another device when preferred serial is offline");
    expect(selectTargetDevice(multiDevices, "") == "83bcffef",
           "auto-select first device when no preferred serial is configured");
    expect(selectTargetDevice({}, "42f159a4").empty(),
           "empty device list returns empty");

    expect(!isBridgeStalled(false, 19), "initial audio not stalled before 2.0s");
    expect(isBridgeStalled(false, 20), "initial audio stalls at 2.0s");
    expect(!isBridgeStalled(true, 49), "active audio not stalled before 5.0s");
    expect(isBridgeStalled(true, 50), "active audio stalls at 5.0s");

    using adb_helpers::AlertKind;
    using adb_helpers::TransportState;
    using adb_helpers::TrayAlertTracker;
    using adb_helpers::collectNetworkFallbackCandidates;
    using adb_helpers::findForwardsOnPort;
    using adb_helpers::formatTrayTooltip;
    using adb_helpers::isNetworkAdbSerial;
    using adb_helpers::parseTrimmedFirstLine;
    using adb_helpers::parseWifiEndpointFromShell;

    expect(isNetworkAdbSerial("10.10.10.231:8888"), "ip:port is network ADB serial");
    expect(isNetworkAdbSerial("adb-42f159a4-abc._adb-tls-connect._tcp"), "mDNS is network ADB serial");
    expect(!isNetworkAdbSerial("42f159a4"), "plain USB serial is not network ADB");

    const auto candidates = collectNetworkFallbackCandidates(
        {"83bcffef", "10.10.10.230:8888", "10.10.10.231:8888"}, "42f159a4");
    expect(candidates.size() == 2 && candidates[0] == "10.10.10.230:8888" &&
           candidates[1] == "10.10.10.231:8888",
           "collect only network ADB candidates and never another USB serial");
    expect(collectNetworkFallbackCandidates({"10.10.10.231:8888"}, "10.10.10.231:8888").empty(),
           "no fallback candidates when preferred serial is already a network serial");
    expect(collectNetworkFallbackCandidates({"10.10.10.231:8888"}, "").empty(),
           "no fallback candidates when preferred serial is empty");

    expect(parseTrimmedFirstLine("  42f159a4 \r\n") == "42f159a4",
           "parse ro.serialno trimmed first line");
    expect(parseTrimmedFirstLine("error: device offline\n42f159a4\n").empty(),
           "reject ro.serialno output with ADB error");

    const std::string k30WifiShell =
        "PORT=8888\n"
        "21: wlan0: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500\n"
        "    inet 10.10.10.231/24 brd 10.10.10.255 scope global wlan0\n";
    expect(parseWifiEndpointFromShell(k30WifiShell) == "10.10.10.231:8888",
           "parse learned Wi-Fi endpoint from wlan0 and service.adb.tcp.port");
    expect(parseWifiEndpointFromShell("PORT=-1\n    inet 10.10.10.231/24\n").empty(),
           "reject disabled tcp port -1");
    expect(parseWifiEndpointFromShell("PORT=\n    inet 10.10.10.231/24\n").empty(),
           "reject empty tcp port");
    expect(parseWifiEndpointFromShell("PORT=8888\n    inet 127.0.0.1/8\n").empty(),
           "reject loopback IPv4");

    const std::string fwdList =
        "10.10.10.231:8888 tcp:27183 localabstract:voxmicsource\n"
        "83bcffef tcp:9999 localabstract:other\n"
        "42f159a4 tcp:27183 localabstract:voxmicsource\n";
    const auto owners = findForwardsOnPort(fwdList, 27183, "localabstract:voxmicsource");
    expect(owners.size() == 2 && owners[0] == "10.10.10.231:8888" && owners[1] == "42f159a4",
           "find all VoxMic forward owners on tcp:27183 without touching unrelated ports");

    expect(formatTrayTooltip(TransportState::UsbReady, true, true, "42f159a4", "42f159a4") ==
           "VoxMic - Streaming (USB: 42f159a4)", "format USB streaming tooltip");
    expect(formatTrayTooltip(TransportState::WifiFallback, false, false, "42f159a4", "10.10.10.231:8888") ==
           "VoxMic - Idle (Wi-Fi: 10.10.10.231:8888)", "format Wi-Fi fallback tooltip");
    expect(formatTrayTooltip(TransportState::Disconnected, false, false, "42f159a4", "") ==
           "VoxMic - Disconnected (USB & Wi-Fi offline: 42f159a4)", "format disconnected tooltip");

    TrayAlertTracker tracker(1000);
    // Cold boot: suppress disconnect alert during 20s startup grace while idle
    expect(tracker.evaluate(2000, TransportState::Disconnected, false, "42f159a4", "").kind == AlertKind::None,
           "no alert immediately on startup disconnect");
    expect(tracker.evaluate(10000, TransportState::Disconnected, false, "42f159a4", "").kind == AlertKind::None,
           "no alert within 20s cold-boot startup grace while idle");
    // USB comes up before grace expires -> silent boot
    expect(tracker.evaluate(12000, TransportState::UsbReady, false, "42f159a4", "42f159a4").kind == AlertKind::None,
           "silent recovery on cold boot when never alerted");
    // Steady state: USB drops to Wi-Fi fallback -> lightweight Info notification once
    const auto fbAlert = tracker.evaluate(30000, TransportState::WifiFallback, false, "42f159a4", "10.10.10.231:8888");
    expect(fbAlert.kind == AlertKind::Info && fbAlert.message == "10.10.10.231:8888 (USB off)",
           "emit compact Info notice when switching to Wi-Fi fallback");
    expect(tracker.evaluate(35000, TransportState::WifiFallback, false, "42f159a4", "10.10.10.231:8888").kind == AlertKind::None,
           "do not repeat Wi-Fi fallback notice");
    // USB returns -> lightweight Success switch-back notice
    const auto usbBack = tracker.evaluate(50000, TransportState::UsbReady, false, "42f159a4", "42f159a4");
    expect(usbBack.kind == AlertKind::Success && usbBack.message == "42f159a4 - Switched back",
           "emit compact Success notice when switching back from Wi-Fi to USB");
    // Both USB and Wi-Fi drop -> wait 5s confirmation, then 1 Warning, no idle spam
    expect(tracker.evaluate(60000, TransportState::Disconnected, false, "42f159a4", "").kind == AlertKind::None,
           "wait 5s before alerting total disconnect");
    const auto lostAlert = tracker.evaluate(65000, TransportState::Disconnected, false, "42f159a4", "");
    expect(lostAlert.kind == AlertKind::Warning && lostAlert.message == "42f159a4 - USB & Wi-Fi off",
           "emit compact Warning after 5s continuous dual-path disconnect");
    expect(tracker.evaluate(80000, TransportState::Disconnected, false, "42f159a4", "").kind == AlertKind::None,
           "never spam Warning while continuously idle disconnected");
    expect(tracker.evaluate(85000, TransportState::Disconnected, true, "42f159a4", "").kind == AlertKind::None,
           "respect 30s cooldown on mic attempt reminder");
    expect(tracker.evaluate(96000, TransportState::Disconnected, true, "42f159a4", "").kind == AlertKind::Warning,
           "remind once when user activates mic after 30s cooldown");
    const auto recAlert = tracker.evaluate(100000, TransportState::UsbReady, false, "42f159a4", "42f159a4");
    expect(recAlert.kind == AlertKind::Success && recAlert.message == "42f159a4 - Reconnected",
           "emit compact Success recovery notice after prior disconnect alert");

    if (failures != 0) {
        std::fprintf(stderr, "adb_control_helpers_test failed: %d checks\n", failures);
        return 1;
    }

    std::puts("adb_control_helpers_test passed");
    return 0;
}
