use super::*;
use hmac::{Hmac, Mac};
use sha2::Sha256;
use std::fs::File;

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
impl Sender {
    pub fn new(c: &Config, dir: PathBuf, key: Vec<u8>) -> Result<Self> {
        let host = c.host.as_deref().unwrap_or("tokn.local");
        ensure!(matches!(c.source.as_str(), "desktop" | "laptop") && key.len() == 32);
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
        Ok(Self {
            url: format!("http://{host}:{port}/v1"),
            source: c.source.clone(),
            dir,
            key,
            boot: None,
        })
    }
    fn send(&mut self, metrics: &Value) -> Result<()> {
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
    pub fn run(mut self, data: Shared) {
        let mut last = Value::Null;
        let mut due = Instant::now();
        let mut delay = 1;
        loop {
            let packet = data.lock().unwrap().snapshot();
            if packet != last || Instant::now() >= due {
                if self.send(&packet).is_ok() {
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
