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

    if (failures != 0) {
        std::fprintf(stderr, "adb_control_helpers_test failed: %d checks\n", failures);
        return 1;
    }

    std::puts("adb_control_helpers_test passed");
    return 0;
}
