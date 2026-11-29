use std::fs;
use std::os::unix::process::ExitStatusExt;
use std::path::{Path, PathBuf};
use std::process::{Child, Command, ExitStatus, Stdio};
use std::thread;
use std::time::{Duration, Instant};

use assert_cmd::Command as AssertCommand;
use predicates::prelude::*;
use tempfile::{tempdir, TempDir};

fn binary() -> &'static str {
    env!("CARGO_BIN_EXE_tinydbg")
}

fn fixtures_dir() -> PathBuf {
    std::env::var_os("TINYDBG_FIXTURES_DIR")
        .expect("TINYDBG_FIXTURES_DIR must be set; run `just test` or set it to the CMake fixture output directory")
        .into()
}

fn fixture(name: &str) -> PathBuf {
    fixtures_dir().join(name)
}

struct Scenario {
    #[allow(dead_code)] // kept alive so the pidfile directory outlives the test
    directory: TempDir,
    pidfile: PathBuf,
}

impl Scenario {
    fn new() -> Self {
        let directory = tempdir().expect("create temp directory");
        let pidfile = directory.path().join("target.pid");
        Scenario { directory, pidfile }
    }

    fn pid(&self) -> Option<i32> {
        fs::read_to_string(&self.pidfile)
            .ok()
            .and_then(|text| text.trim().parse().ok())
    }

    fn require_pid(&self) -> i32 {
        let deadline = Instant::now() + Duration::from_secs(5);
        while Instant::now() < deadline {
            if let Some(pid) = self.pid() {
                return pid;
            }
            thread::sleep(Duration::from_millis(10));
        }
        panic!("the fixture never wrote a valid pid file");
    }
}

fn debugger(pidfile: &Path) -> AssertCommand {
    let mut command = AssertCommand::new(binary());
    command.env("TINYDBG_TEST_PIDFILE", pidfile);
    command
}

fn wait_for_file(path: &Path, timeout: Duration) -> bool {
    let deadline = Instant::now() + timeout;
    while Instant::now() < deadline {
        if path.exists() {
            return true;
        }
        thread::sleep(Duration::from_millis(10));
    }
    path.exists()
}

fn pid_alive(pid: i32) -> bool {
    Path::new(&format!("/proc/{pid}")).exists()
}

fn wait_pid_gone(pid: i32, timeout: Duration) -> bool {
    let deadline = Instant::now() + timeout;
    while Instant::now() < deadline {
        if !pid_alive(pid) {
            return true;
        }
        thread::sleep(Duration::from_millis(10));
    }
    !pid_alive(pid)
}

fn process_state(pid: i32) -> Option<char> {
    let status = fs::read_to_string(format!("/proc/{pid}/status")).ok()?;
    let line = status.lines().find(|line| line.starts_with("State:"))?;
    line.split_whitespace().nth(1)?.chars().next()
}

fn send_signal(pid: i32, signal: &str) {
    // Use the shell builtin so the tests do not depend on procps/coreutils
    // being installed in a minimal CI image.  pid is numeric.
    let status = Command::new("/bin/sh")
        .arg("-c")
        .arg(format!("kill -{signal} {pid}"))
        .status()
        .expect("run kill");
    assert!(status.success(), "kill -{signal} {pid} failed");
}

fn kill_process(pid: i32) {
    send_signal(pid, "KILL");
}

fn wait_timeout(child: &mut Child, timeout: Duration) -> Option<ExitStatus> {
    let deadline = Instant::now() + timeout;
    loop {
        match child.try_wait().expect("wait for child") {
            Some(status) => return Some(status),
            None if Instant::now() >= deadline => {
                let _ = child.kill();
                return child.wait().ok();
            }
            None => thread::sleep(Duration::from_millis(10)),
        }
    }
}

struct TargetChild {
    child: Child,
}

impl TargetChild {
    fn spawn(fixture: &Path, pidfile: &Path) -> Self {
        let child = Command::new(fixture)
            .env("TINYDBG_TEST_PIDFILE", pidfile)
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .spawn()
            .expect("spawn long-running fixture");
        TargetChild { child }
    }

    fn pid(&self) -> i32 {
        self.child.id() as i32
    }

    fn alive(&mut self) -> bool {
        self.child
            .try_wait()
            .expect("query target status")
            .is_none()
    }
}

impl Drop for TargetChild {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

#[test]
fn batch_breakpoint_step_registers_memory_disassembly_maps() {
    let scenario = Scenario::new();
    let fixture = fixture("breakpoint_target");
    let mut command = debugger(&scenario.pidfile);
    command
        .args([
            "--batch",
            "-ex",
            "b main",
            "-ex",
            "c",
            "-ex",
            "regs",
            "-ex",
            "x/4xb g_buffer",
            "-ex",
            "disas",
            "-ex",
            "si",
            "-ex",
            "regs",
            "-ex",
            "maps",
        ])
        .arg("run")
        .arg("--")
        .arg(&fixture);
    command
        .assert()
        .success()
        .stdout(predicate::str::contains("Breakpoint 1 at 0x"))
        .stdout(predicate::str::contains("Breakpoint 1, 0x"))
        .stdout(predicate::str::contains("rip=0x"))
        .stdout(predicate::str::contains("10 11 12 13"))
        .stdout(predicate::str::contains("push"))
        .stdout(predicate::str::contains("r-xp"))
        .stdout(predicate::str::contains(fixture.to_string_lossy()));

    let pid = scenario.require_pid();
    assert!(wait_pid_gone(pid, Duration::from_secs(5)));
}

#[test]
fn batch_continue_to_exit() {
    let scenario = Scenario::new();
    let fixture = fixture("hello");
    let mut command = debugger(&scenario.pidfile);
    command
        .args(["--batch", "-ex", "c"])
        .arg("run")
        .arg("--")
        .arg(&fixture);
    command.assert().success();

    let pid = scenario.require_pid();
    assert!(wait_pid_gone(pid, Duration::from_secs(5)));
}

#[test]
fn batch_crash_reports_signal_and_exit_code_five() {
    let scenario = Scenario::new();
    let fixture = fixture("crash_target");
    let mut command = debugger(&scenario.pidfile);
    command
        .args(["--batch", "-ex", "c", "-ex", "c"])
        .arg("run")
        .arg("--")
        .arg(&fixture);
    command
        .assert()
        .code(5)
        .stdout(predicate::str::contains("received signal SIGSEGV"))
        .stdout(predicate::str::contains("terminated by signal SIGSEGV"));

    let pid = scenario.require_pid();
    assert!(wait_pid_gone(pid, Duration::from_secs(5)));
}

#[test]
fn batch_signal_is_redelivered() {
    let scenario = Scenario::new();
    let fixture = fixture("signal_target");
    let mut command = debugger(&scenario.pidfile);
    command
        .args(["--batch", "-ex", "c", "-ex", "c"])
        .arg("run")
        .arg("--")
        .arg(&fixture);
    command
        .assert()
        .success()
        .stdout(predicate::str::contains("received signal SIGUSR1"))
        .stdout(predicate::str::contains("exited with code 0"));

    let pid = scenario.require_pid();
    assert!(wait_pid_gone(pid, Duration::from_secs(5)));
}

#[test]
fn batch_runtime_exec_is_reported() {
    let scenario = Scenario::new();
    let fixture = fixture("exec_target");
    let mut command = debugger(&scenario.pidfile);
    command
        .args(["--batch", "-ex", "c", "-ex", "c"])
        .arg("run")
        .arg("--")
        .arg(&fixture);
    command
        .assert()
        .success()
        .stdout(predicate::str::contains("exec'd a new image"))
        .stdout(predicate::str::contains("exited with code 0"));

    let pid = scenario.require_pid();
    assert!(wait_pid_gone(pid, Duration::from_secs(5)));
}

#[test]
fn batch_pie_symbol_resolution_is_unsupported() {
    let scenario = Scenario::new();
    let fixture = fixture("pie_target");
    let mut command = debugger(&scenario.pidfile);
    command
        .args(["--batch", "-ex", "b main"])
        .arg("run")
        .arg("--")
        .arg(&fixture);
    command
        .assert()
        .code(1)
        .stderr(predicate::str::contains("PIE"));
}

#[test]
fn batch_detach_leaves_target_running() {
    let scenario = Scenario::new();
    let fixture = fixture("longrun_target");
    let mut command = debugger(&scenario.pidfile);
    command
        .args(["--batch", "-ex", "b main", "-ex", "c", "-ex", "detach"])
        .arg("run")
        .arg("--")
        .arg(&fixture);
    command
        .assert()
        .success()
        .stdout(predicate::str::contains("Detached from process"));

    let pid = scenario.require_pid();
    assert!(pid_alive(pid), "detached target exited unexpectedly");
    assert_ne!(
        process_state(pid),
        Some('T'),
        "detached target was left stopped"
    );
    kill_process(pid);
    assert!(wait_pid_gone(pid, Duration::from_secs(5)));
}

#[test]
fn attach_and_detach() {
    let scenario = Scenario::new();
    let fixture = fixture("longrun_target");
    let mut target = TargetChild::spawn(&fixture, &scenario.pidfile);
    assert!(wait_for_file(&scenario.pidfile, Duration::from_secs(5)));
    let pid = target.pid();

    let output = Command::new(binary())
        .args(["--batch", "-ex", "detach", "attach"])
        .arg(pid.to_string())
        .output()
        .expect("run tinydbg attach");
    if !output.status.success() && output.status.code() == Some(3) {
        let stderr = String::from_utf8_lossy(&output.stderr).to_lowercase();
        if stderr.contains("permission")
            || stderr.contains("denied")
            || stderr.contains("yama")
            || stderr.contains("ptrace")
        {
            eprintln!(
                "skipping attach test: ptrace attach was not permitted: {}",
                String::from_utf8_lossy(&output.stderr).trim()
            );
            return;
        }
    }
    assert!(
        output.status.success(),
        "attach/detach failed: {}",
        String::from_utf8_lossy(&output.stderr)
    );
    assert!(String::from_utf8_lossy(&output.stdout).contains("Detached from process"));
    assert!(target.alive(), "detached target exited unexpectedly");
    assert_ne!(
        process_state(pid),
        Some('T'),
        "detached target was left stopped"
    );
}

#[test]
fn sigint_does_not_leave_a_stopped_spawned_target() {
    let scenario = Scenario::new();
    let fixture = fixture("longrun_target");
    let mut debugger = Command::new(binary())
        .args(["--batch", "-ex", "c"])
        .arg("run")
        .arg("--")
        .arg(&fixture)
        .env("TINYDBG_TEST_PIDFILE", &scenario.pidfile)
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .expect("spawn tinydbg");
    assert!(wait_for_file(&scenario.pidfile, Duration::from_secs(5)));
    let target_pid = scenario.require_pid();

    send_signal(debugger.id() as i32, "INT");

    let exit = wait_timeout(&mut debugger, Duration::from_secs(5)).expect("tinydbg did not exit");
    assert!(
        exit.signal() == Some(2) || exit.code() == Some(130),
        "tinydbg did not terminate on SIGINT: {exit:?}"
    );
    assert!(
        wait_pid_gone(target_pid, Duration::from_secs(5)),
        "spawned target was left behind after debugger SIGINT"
    );
}

#[test]
fn batch_symbol_error_stops_and_cleans_up() {
    let scenario = Scenario::new();
    let fixture = fixture("breakpoint_target");
    let mut command = debugger(&scenario.pidfile);
    command
        .args([
            "--batch",
            "-ex",
            "b main",
            "-ex",
            "c",
            "-ex",
            "b no_such_tinydbg_symbol",
        ])
        .arg("run")
        .arg("--")
        .arg(&fixture);
    command
        .assert()
        .code(1)
        .stderr(predicate::str::contains("not found"));

    let pid = scenario.require_pid();
    assert!(wait_pid_gone(pid, Duration::from_secs(5)));
}

#[test]
fn batch_unknown_command_stops_and_cleans_up() {
    let scenario = Scenario::new();
    let fixture = fixture("breakpoint_target");
    let mut command = debugger(&scenario.pidfile);
    command
        .args(["--batch", "-ex", "b main", "-ex", "c", "-ex", "frobnicate"])
        .arg("run")
        .arg("--")
        .arg(&fixture);
    command
        .assert()
        .code(1)
        .stderr(predicate::str::contains("unknown command"));

    let pid = scenario.require_pid();
    assert!(wait_pid_gone(pid, Duration::from_secs(5)));
}

#[test]
fn batch_output_has_no_color() {
    let scenario = Scenario::new();
    let fixture = fixture("hello");
    let mut command = debugger(&scenario.pidfile);
    command
        .args(["--batch", "--no-color", "-ex", "c"])
        .arg("run")
        .arg("--")
        .arg(&fixture);
    command
        .assert()
        .success()
        .stdout(predicate::str::contains("\u{1b}").not())
        .stderr(predicate::str::contains("\u{1b}").not());

    let pid = scenario.require_pid();
    assert!(wait_pid_gone(pid, Duration::from_secs(5)));
}

#[test]
fn usage_errors_exit_with_two() {
    AssertCommand::new(binary()).assert().code(2);

    let fixture = fixture("hello");

    let mut batch_without_execute = AssertCommand::new(binary());
    batch_without_execute
        .args(["--batch", "run", "--"])
        .arg(&fixture)
        .assert()
        .code(2)
        .stderr(predicate::str::contains("--batch requires"));

    let mut execute_without_batch = AssertCommand::new(binary());
    execute_without_batch
        .args(["-ex", "c", "run", "--"])
        .arg(&fixture)
        .assert()
        .code(2)
        .stderr(predicate::str::contains("-ex requires --batch"));

    AssertCommand::new(binary())
        .args(["attach", "0"])
        .assert()
        .code(2);
}
