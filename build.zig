//! Builds Hush Hush for 64-bit Windows with `zig build`, from any host.
//! Output goes to zig-out/bin.

const std = @import("std");

const c_flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Werror" };

pub fn build(b: *std.Build) void {
    const target = b.resolveTargetQuery(.{ .cpu_arch = .x86_64, .os_tag = .windows, .abi = .gnu });

    // The envelope links no C runtime: loading it would triple start-up time.
    const envelope = b.createModule(.{ .target = target, .optimize = .ReleaseSmall, .link_libc = false, .strip = true });
    envelope.addIncludePath(std.Build.LazyPath.zig_lib.path(b, "libc/include/any-windows-any"));
    envelope.addCSourceFiles(.{ .files = &.{"src/envelope/hush.c"}, .flags = c_flags });
    envelope.linkSystemLibrary("kernel32", .{});

    const hush = b.addExecutable(.{ .name = "hush", .root_module = envelope });
    hush.subsystem = .windows;
    hush.entry = .{ .symbol_name = "hush_entry" };
    b.installArtifact(hush);

    const cli = b.createModule(.{ .target = target, .optimize = .ReleaseSmall, .link_libc = true, .strip = true });
    cli.addCSourceFiles(.{
        .files = &.{ "src/cli/main.c", "src/cli/claude.c", "src/cli/console_host.c", "src/cli/envelopes.c", "src/cli/files.c", "src/cli/json.c" },
        .flags = c_flags,
    });
    cli.linkSystemLibrary("advapi32", .{});
    const hushhush = b.addExecutable(.{ .name = "hushhush", .root_module = cli });
    hushhush.mingw_unicode_entry_point = true;
    b.installArtifact(hushhush);

    // `zig build tests` builds the test program; run it on Windows as
    // `envelope_test.exe zig-out\bin\hush.exe`.
    const tests = b.createModule(.{ .target = target, .optimize = .ReleaseSafe, .link_libc = true });
    tests.addCSourceFiles(.{ .files = &.{"tests/envelope_test.c"}, .flags = c_flags });
    const envelope_test = b.addExecutable(.{ .name = "envelope_test", .root_module = tests });
    envelope_test.mingw_unicode_entry_point = true;
    const tests_step = b.step("tests", "Build the test programs");
    tests_step.dependOn(&b.addInstallArtifact(envelope_test, .{}).step);
}
