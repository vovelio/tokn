use serde_json::{json, Value};
use std::{
    fs,
    os::unix::fs::PermissionsExt,
    path::Path,
    process::Command,
    time::{Duration, Instant},
};

fn cli(home: &Path) -> Command {
    let mut c = Command::new(env!("CARGO_BIN_EXE_tokn"));
    c.env_clear().env("HOME", home).env("PATH", home);
    c
}
fn read(home: &Path, arg: &str) -> String {
    let o = cli(home).arg(arg).output().unwrap();
    assert!(o.status.success(), "{:?}", o.stderr);
    String::from_utf8(o.stdout).unwrap()
}
fn configured(home: &Path, config: Value) {
    let dir = home.join(".config/tokn");
    fs::create_dir_all(&dir).unwrap();
    fs::write(dir.join("config.json"), config.to_string()).unwrap();
    let key = dir.join("pairing.key");
    fs::write(&key, [7; 32]).unwrap();
    fs::set_permissions(key, fs::Permissions::from_mode(0o600)).unwrap();
}

#[test]
fn commands() {
    let home = tempfile::tempdir().unwrap();
    let h = home.path();
    assert_eq!(read(h, "version"), read(h, "--version"));
    assert_eq!(read(h, "-h"), read(h, "--help"));
    for cmd in ["status", "doctor", "stats", "activity", "unexpected"] {
        assert!(!cli(h).arg(cmd).output().unwrap().status.success());
    }
    assert!(!cli(h)
        .args(["status", "version"])
        .output()
        .unwrap()
        .status
        .success());
    assert_eq!(fs::read_dir(h).unwrap().count(), 0);
}

#[test]
fn discovery_is_passive() {
    let home = tempfile::tempdir().unwrap();
    let h = home.path();
    configured(h, json!({"source":"desktop"}));
    for tool in ["codex", "opencode"] {
        fs::write(h.join(tool), "#!/bin/sh\n: > \"$HOME/invoked\"").unwrap();
        fs::set_permissions(h.join(tool), fs::Permissions::from_mode(0o755)).unwrap();
    }
    fs::create_dir_all(h.join(".codex/sessions")).unwrap();
    assert_eq!(read(h, "doctor").matches("PATH — да").count(), 2);
    assert!(!h.join("invoked").exists());
    let status = read(h, "status");
    assert!(
        status.contains("остановлен")
            && status.contains("Codex — нет")
            && status.contains("OpenCode — нет")
    );
    assert!(!cli(h).arg("activity").output().unwrap().status.success());
    let key = h.join(".config/tokn/pairing.key");
    fs::set_permissions(&key, fs::Permissions::from_mode(0o644)).unwrap();
    assert!(!cli(h).arg("doctor").output().unwrap().status.success());
    fs::remove_file(&key).unwrap();
    std::os::unix::fs::symlink(h.join("codex"), key).unwrap();
    assert!(!cli(h).arg("doctor").output().unwrap().status.success());
}

#[test]
fn stats_and_legacy_json() {
    let home = tempfile::tempdir().unwrap();
    let dir = home.path().join(".local/state/tokn");
    fs::create_dir_all(&dir).unwrap();
    let stats = json!({"status":"private","key_usage_kopecks":{"daily":0,"monthly":1234},"organization_spent_kopecks":-5});
    fs::write(dir.join("polza.json"), stats.to_string()).unwrap();
    assert_eq!(
        serde_json::from_str::<Value>(&read(home.path(), "--stats")).unwrap(),
        stats
    );
    let result = read(home.path(), "stats");
    for expected in ["0,00 ₽", "12,34 ₽", "-0,05 ₽", "Неделя — нет данных"] {
        assert!(result.contains(expected));
    }
    assert!(!result.contains("private"));
}

#[test]
fn process_lock_and_failed_delivery() {
    let home = tempfile::tempdir().unwrap();
    let h = home.path();
    let socket = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
    configured(
        h,
        json!({"source":"desktop","host":"127.0.0.1","port":socket.local_addr().unwrap().port()}),
    );
    let mut child = cli(h).stderr(std::process::Stdio::null()).spawn().unwrap();
    let deadline = Instant::now() + Duration::from_secs(5);
    let result = loop {
        let s = read(h, "status");
        if s.contains("ошибка") || Instant::now() > deadline {
            break s;
        }
        std::thread::sleep(Duration::from_millis(50));
    };
    child.kill().unwrap();
    child.wait().unwrap();
    assert!(result.contains("запущен") && result.contains("ошибка"));
    assert!(read(h, "status").contains("остановлен"));
}

#[test]
fn activity_and_legacy_json() {
    let home = tempfile::tempdir().unwrap();
    let h = home.path();
    configured(h, json!({"codex_dir":"~/example.jsonl"}));
    let t = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_secs()
        - 1;
    let lines = [
        json!({"type":"session_meta","timestamp":t,"payload":{"id":"private-id"}}),
        json!({"type":"event_msg","timestamp":t,"payload":{"type":"task_started"}}),
        json!({"type":"turn_context","timestamp":t,"payload":{"model":"gpt-5"}}),
    ];
    fs::write(
        h.join("example.jsonl"),
        lines
            .iter()
            .map(Value::to_string)
            .collect::<Vec<_>>()
            .join("\n"),
    )
    .unwrap();
    let rows: Value = serde_json::from_str(&read(h, "--activity")).unwrap();
    assert_eq!(rows[0]["state"], "running");
    let result = read(h, "activity");
    assert!(result.contains("running") && result.contains("gpt-5"));
    assert!(!result.contains("private-id"));
}

#[test]
fn status_shows_acceptance_only_while_agent_is_running() {
    use std::io::{BufRead, BufReader, Read, Write};
    let home = tempfile::tempdir().unwrap();
    let h = home.path();
    let socket = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
    configured(
        h,
        json!({"source":"desktop","host":"127.0.0.1","port":socket.local_addr().unwrap().port()}),
    );
    let server = std::thread::spawn(move || {
        for method in ["GET /v1/boot", "POST /v1/state"] {
            let (mut client, _) = socket.accept().unwrap();
            client
                .set_read_timeout(Some(Duration::from_secs(3)))
                .unwrap();
            let mut reader = BufReader::new(&client);
            let mut request = String::new();
            while !request.ends_with("\r\n\r\n") {
                assert!(reader.read_line(&mut request).unwrap() > 0);
            }
            assert!(request.starts_with(method));
            if method.starts_with("GET") {
                let body = json!({"boot_id":"b".repeat(32)}).to_string();
                write!(
                    client,
                    "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: {}\r\n\r\n{}",
                    body.len(),
                    body
                )
                .unwrap();
            } else {
                let length: usize = request
                    .lines()
                    .find_map(|line| {
                        let (key, value) = line.split_once(':')?;
                        key.eq_ignore_ascii_case("content-length")
                            .then(|| value.trim().parse().unwrap())
                    })
                    .unwrap();
                assert!(length <= 4096);
                reader.read_exact(&mut vec![0; length]).unwrap();
                write!(
                    client,
                    "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n"
                )
                .unwrap();
            }
        }
    });
    let mut child = cli(h).stderr(std::process::Stdio::null()).spawn().unwrap();
    let deadline = Instant::now() + Duration::from_secs(5);
    let status = loop {
        let s = read(h, "status");
        if s.contains("принята") || Instant::now() > deadline {
            break s;
        }
        std::thread::sleep(Duration::from_millis(50));
    };
    child.kill().unwrap();
    child.wait().unwrap();
    assert!(status.contains("принята"));
    server.join().unwrap();
    assert!(!read(h, "status").contains("принята"));
}
