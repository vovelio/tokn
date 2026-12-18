use super::*;
use hmac::{Hmac, Mac};
use sha2::Sha256;
use std::fs::File;
use std::os::unix::fs::FileExt;

fn valid(s: &str) -> bool {
    s.len() == 32 && s.bytes().all(|c| c.is_ascii_hexdigit())
}
fn signature(key: &[u8], bytes: &[u8]) -> String {
    let mut mac = Hmac::<Sha256>::new_from_slice(key).expect("HMAC supports arbitrary keys");
    mac.update(bytes);
    hex::encode(mac.finalize().into_bytes())
}

// Commit a counter before sending, including when a response might be lost.
fn reserve(dir: &Path, source: &str, boot: &str) -> Result<u64> {
    let lock = File::options()
        .create(true)
        .append(true)
        .mode(0o600)
        .open(dir.join(format!("{source}.lock")))?;
    lock.lock()?;
    let path = dir.join(format!("{source}.json"));
    let seq = match fs::read(&path) {
        Ok(bytes) => {
            let old: Value = serde_json::from_slice(&bytes)?;
            ensure!(old["boot_id"].as_str().is_some_and(valid));
            let n = old["seq"].as_u64().filter(|n| *n > 0).context("counter")?;
            if old["boot_id"] == boot {
                n.checked_add(1).context("overflow")?
            } else {
                1
            }
        }
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => 1,
        Err(e) => return Err(e.into()),
    };
    save(&path, &json!({"boot_id":boot,"seq":seq}))?;
    Ok(seq)
}
pub struct Sender {
    url: String,
    source: String,
    key: Vec<u8>,
    dir: PathBuf,
    boot: Option<String>,
}
pub fn endpoint(c: &Config) -> Result<String> {
    let host = c.host.as_deref().unwrap_or("tokn.local");
    ensure!(matches!(c.source.as_str(), "desktop" | "laptop"));
    ensure!(
        !host.is_empty()
            && host
                .bytes()
                .all(|ch| ch.is_ascii_alphanumeric() || b".:-".contains(&ch))
    );
    let host = if host.contains(':') {
        format!("[{}]", host.parse::<std::net::Ipv6Addr>()?)
    } else {
        host.to_string()
    };
    let port = c.port.unwrap_or(80);
    ensure!(port > 0);
    Ok(format!("http://{host}:{port}/v1"))
}
impl Sender {
    pub fn new(c: &Config, dir: PathBuf, key: Vec<u8>) -> Result<Self> {
        ensure!(key.len() == 32);
        let url = endpoint(c)?;
        Ok(Self {
            url,
            source: c.source.clone(),
            dir,
            key,
            boot: None,
        })
    }
    fn send(&mut self, metrics: &Value) -> Result<()> {
        let metrics = project(metrics)?;
        for _ in 0..2 {
            let http = ureq::AgentBuilder::new()
                .redirects(0)
                .timeout(Duration::from_secs(2))
                .build();
            if self.boot.is_none() {
                let r = http.get(&format!("{}/boot", self.url)).call()?;
                ensure!(r.status() == 200);
                let v = read_json(r, 1024)?;
                self.boot = Some(
                    v["boot_id"]
                        .as_str()
                        .filter(|s| valid(s))
                        .context("boot")?
                        .into(),
                );
            }
            let boot = self.boot.as_deref().unwrap();
            let seq = reserve(&self.dir, &self.source, boot)?;
            let mut body = metrics.clone();
            body["source"] = json!(self.source);
            body["boot_id"] = json!(boot);
            body["v"] = json!(1);
            body["seq"] = json!(seq);
            body["sent_at"] = json!(now());
            let bytes = serde_json::to_vec(&body)?;
            ensure!(bytes.len() <= 4096);
            match http
                .post(&format!("{}/state", self.url))
                .set("Content-Type", "application/json")
                .set("X-TOKN-Signature", &signature(&self.key, &bytes))
                .send_bytes(&bytes)
            {
                Ok(r) if r.status() == 204 => return Ok(()),
                Err(ureq::Error::Status(409, _)) => self.boot = None,
                _ => anyhow::bail!("delivery"),
            }
        }
        anyhow::bail!("rejected")
    }
    pub fn run(mut self, data: Shared, guard: File) {
        let mut delivery = None;
        let mut last = Value::Null;
        let mut due = Instant::now();
        let mut delay = 1;
        loop {
            let packet = data.lock().unwrap().snapshot();
            if packet != last || Instant::now() >= due {
                let accepted = self.send(&packet).is_ok();
                if delivery != Some(accepted)
                    && guard
                        .write_all_at(if accepted { b"1" } else { b"0" }, 0)
                        .is_ok()
                {
                    delivery = Some(accepted);
                }
                if accepted {
                    last = packet;
                    delay = 1;
                    due = Instant::now() + Duration::from_secs(10);
                } else {
                    self.boot = None;
                    eprintln!("TOKN: delivery failed, retry in {delay}s");
                    sleep(delay);
                    delay = (delay * 2).min(60);
                    continue;
                }
            }
            sleep(1)
        }
    }
}
#[test]
fn vectors() {
    let key: Vec<_> = (0..32).collect();
    assert_eq!(
        signature(&key, include_bytes!("../../examples/desktop.json")),
        "ea77e79eb689e135e408d05e62d7a5358dbab18ed9d075bef890de7e65e5f338"
    );
    assert_eq!(
        signature(&key, include_bytes!("../../examples/laptop.json")),
        "5a94a6b33c46a30c33024f053d63e8d45f9a7cdd8aa3f512eaa6fc50d737e8b1"
    );
}
#[test]
fn persistence() -> Result<()> {
    let d = tempfile::tempdir()?;
    let boot = "a".repeat(32);
    assert_eq!(reserve(d.path(), "desktop", &boot)?, 1);
    assert_eq!(reserve(d.path(), "desktop", &boot)?, 2);
    assert_eq!(reserve(d.path(), "desktop", &"b".repeat(32))?, 1);
    fs::write(d.path().join("desktop.json"), "broken")?;
    assert!(reserve(d.path(), "desktop", &boot).is_err());
    Ok(())
}

// Keep local diagnostics, expense statistics and task timings off the v1 wire,
// even when a collector starts attaching them to its local records.
fn project(metrics: &Value) -> Result<Value> {
    let mut packet = json!({});
    let mut ids = std::collections::HashSet::new();
    for (group, limit, keys) in [
        (
            "sessions",
            6,
            &["id", "tool", "model", "state", "tokens"][..],
        ),
        (
            "quotas",
            8,
            &[
                "provider",
                "account",
                "window_s",
                "used_pct",
                "reset_at",
                "observed_at",
            ],
        ),
        (
            "balances",
            2,
            &["provider", "account", "available_kopecks", "observed_at"],
        ),
    ] {
        let rows = metrics[group].as_array().context("missing group")?;
        ensure!(rows.len() <= limit);
        let mut clean = Vec::with_capacity(rows.len());
        for row in rows {
            let mut item = json!({});
            for &key in keys {
                let v = row.get(key).context("missing field")?;
                let valid = match key {
                    "tool" => matches!(v.as_str(), Some("codex" | "opencode")),
                    "state" => matches!(
                        v.as_str(),
                        Some("running" | "permission" | "idle" | "error")
                    ),
                    "provider" | "account" | "model" | "id" => v.as_str().is_some_and(|s| {
                        (1..=48).contains(&s.len())
                            && !s.contains(['/', '\\'])
                            && !s.chars().any(char::is_control)
                    }),
                    "tokens" => v.is_null() || v.is_u64(),
                    "window_s" => v.as_u64().is_some_and(|x| x > 0),
                    "used_pct" => v.as_f64().is_some_and(|x| (0.0..=100.0).contains(&x)),
                    "available_kopecks" => v.is_i64(),
                    _ => v.is_u64(),
                };
                ensure!(valid, "invalid field");
                item[key] = v.clone();
            }
            if group == "sessions" {
                ensure!(ids.insert(row["id"].as_str().context("id")?));
            }
            clean.push(item);
        }
        packet[group] = Value::Array(clean);
    }
    Ok(packet)
}

#[test]
fn only_v1_fields() -> Result<()> {
    let mut sample: Value = serde_json::from_slice(include_bytes!("../../examples/desktop.json"))?;
    sample["sessions"][0]["started_at"] = json!(123);
    sample["balances"][0]["spending"] = json!(1);
    sample["quotas"][0]["path"] = json!("private");
    let clean = project(&sample)?;
    assert_eq!(clean.as_object().unwrap().len(), 3);
    for forbidden in ["started_at", "spending", "private", "boot_id"] {
        assert!(!clean.to_string().contains(forbidden));
    }
    let mut invalid = sample.clone();
    invalid["sessions"][0]["model"] = json!("/private");
    assert!(project(&invalid).is_err());
    invalid = sample.clone();
    invalid["sessions"][0]["tokens"] = Value::Null;
    assert!(project(&invalid).is_ok());
    invalid["sessions"]
        .as_array_mut()
        .unwrap()
        .push(sample["sessions"][0].clone());
    assert!(project(&invalid).is_err());
    sample["quotas"][0]["used_pct"] = json!(101);
    assert!(project(&sample).is_err());
    Ok(())
}

// Contract prototype. Never select a draft format in the shipping sender.
#[cfg(test)]
mod contract_v11 {
    use super::*;

    fn encode(input: &Value, boot_reply: &Value) -> Result<Vec<u8>> {
        let mut base = project(input)?;
        for name in ["boot_id", "source", "seq", "sent_at"] {
            base[name] = input[name].clone();
        }
        base["v"] = json!(1);
        let fallback = serde_json::to_vec(&base)?;
        ensure!(fallback.len() <= 4096);
        if boot_reply["max_minor"].as_u64().unwrap_or(0) < 1 {
            return Ok(fallback);
        }
        base["minor"] = json!(1);
        if let Some(flag) = input["sessions_truncated"].as_bool() {
            base["sessions_truncated"] = json!(flag);
        }
        for (group, fields) in [
            (
                "activity",
                "id run_id last_activity_at started_at completed_at outcome duration_ms",
            ),
            ("recent_models", "tool model active_at"),
            (
                "spending",
                "account key_alias kind start_at end_at spent_kopecks observed_at",
            ),
            ("integrations", "service state checked_at retry_at"),
        ] {
            if let Some(rows) = input[group].as_array() {
                base[group] = Value::Array(
                    rows.iter()
                        .map(|row| {
                            let mut item = json!({});
                            for key in fields.split_whitespace() {
                                if let Some(v) = row.get(key) {
                                    item[key] = v.clone();
                                }
                            }
                            item
                        })
                        .collect(),
                );
            }
        }
        let bytes = serde_json::to_vec(&base)?;
        Ok(if bytes.len() <= 4096 { bytes } else { fallback })
    }

    #[test]
    fn exact_bytes_and_downgrade() -> Result<()> {
        for (offset, raw, expected) in [
            (
                0u8,
                include_bytes!("../../examples/v1.1/desktop.json").as_slice(),
                "dc9b7749a1bd27556b32cf22a6de3b0306cc67bbcc400cdfff0eccf224a9ee9c",
            ),
            (
                32,
                include_bytes!("../../examples/v1.1/laptop.json").as_slice(),
                "5264f96b0fc96e93b590d8f37f6787919a7bb4461bc6de99598f30aec96f5a2e",
            ),
        ] {
            let mut input: Value = serde_json::from_slice(raw)?;
            input["spending"][0]["private"] = json!("synthetic-only");
            let reply = json!({"max_minor":1});
            let body = encode(&input, &reply)?;
            assert_eq!(body, raw);
            assert_eq!(
                signature(&(offset..offset + 32).collect::<Vec<_>>(), &body),
                expected
            );
            let legacy = encode(&input, &json!({}))?;
            let old: Value = serde_json::from_slice(&legacy)?;
            assert_eq!(old.as_object().unwrap().len(), 8);
            assert_eq!(old["sessions"], input["sessions"]);
            input["activity"][0]["run_id"] = json!("x".repeat(4096));
            assert_eq!(encode(&input, &reply)?, legacy);
        }
        Ok(())
    }
}
