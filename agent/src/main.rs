mod cli;
mod codex;
mod opencode;
mod polza;
mod transport;
use anyhow::{ensure, Context, Result};
use serde::Deserialize;
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use std::{
    fs,
    io::{Read, Write},
    os::unix::fs::{DirBuilderExt, MetadataExt, OpenOptionsExt},
    path::{Path, PathBuf},
    sync::{Arc, Mutex},
    thread,
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};

#[derive(Deserialize)]
struct Config {
    #[serde(default)]
    source: String,
    host: Option<String>,
    port: Option<u16>,
    codex_dir: Option<PathBuf>,
    codex_socket: Option<PathBuf>,
    codex_account: Option<String>,
    #[serde(default)]
    show_subagents: bool,
    opencode_port: Option<u16>,
    polza: Option<bool>,
    polza_account: Option<String>,
}
fn now() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_secs()
}
fn sleep(s: u64) {
    thread::sleep(Duration::from_secs(s))
}
fn alias(prefix: &str, id: &str) -> String {
    format!(
        "{prefix}-{}",
        &hex::encode(Sha256::digest(id.as_bytes()))[..20]
    )
}
fn priority(s: &str) -> u8 {
    match s {
        "permission" => 0,
        "running" => 1,
        "error" => 2,
        _ => 3,
    }
}
fn account(a: Option<String>) -> Result<String> {
    let a = a.unwrap_or_else(|| "main".into());
    ensure!(
        (1..=48).contains(&a.len()) && a.chars().all(|c| c.is_alphanumeric() || "_.-".contains(c))
    );
    Ok(a)
}
fn read_json(r: ureq::Response, limit: u64) -> Result<Value> {
    let mut buf = Vec::new();
    r.into_reader().take(limit + 1).read_to_end(&mut buf)?;
    ensure!(buf.len() <= limit as usize);
    Ok(serde_json::from_slice(&buf)?)
}
fn secret(path: PathBuf) -> Result<Vec<u8>> {
    let f = fs::OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(path)?;
    let meta = f.metadata()?;
    ensure!(meta.is_file() && meta.uid() == unsafe { libc::getuid() } && meta.mode() & 0o077 == 0);
    let mut bytes = Vec::new();
    f.take(4097).read_to_end(&mut bytes)?;
    ensure!((1..=4096).contains(&bytes.len()));
    Ok(bytes)
}
fn save(path: &Path, v: &Value) -> Result<()> {
    let dir = path.parent().context("state")?;
    let mut tmp = tempfile::NamedTempFile::new_in(dir)?;
    tmp.write_all(&serde_json::to_vec(v)?)?;
    tmp.as_file().sync_all()?;
    tmp.persist(path)?;
    fs::File::open(dir)?.sync_all()?;
    Ok(())
}
#[derive(Default)]
struct Data {
    cx: Vec<Value>,
    oc: Vec<Value>,
    quotas: Vec<Value>,
    balance: Option<Value>,
}
type Shared = Arc<Mutex<Data>>;
impl Data {
    fn snapshot(&self) -> Value {
        let t = now();
        let mut sessions: Vec<_> = self.oc.iter().chain(&self.cx).collect();
        sessions.sort_by_key(|s| priority(s["state"].as_str().unwrap_or_default()));
        sessions.truncate(6);
        let quotas: Vec<_> = self
            .quotas
            .iter()
            .filter(|q| {
                q["reset_at"].as_u64().unwrap_or(0) > t
                    && q["observed_at"].as_u64().is_some_and(|x| x <= t)
            })
            .collect();
        let balances: Vec<_> = self
            .balance
            .iter()
            .filter(|b| b["observed_at"].as_u64().is_some_and(|x| x <= t))
            .collect();
        json!({"sessions":sessions,"quotas":quotas,"balances":balances})
    }
}
fn serve(home: &Path) -> Result<()> {
    let dir = home.join(".config/tokn");
    let state = home.join(".local/state/tokn");
    let mut c: Config = serde_json::from_slice(&fs::read(dir.join("config.json"))?)?;
    let cx = c.codex_dir.take().map(|p| cli::expand(home, &p));
    let socket = c.codex_socket.take().map(|p| cli::expand(home, &p));
    fs::DirBuilder::new()
        .mode(0o700)
        .recursive(true)
        .create(&state)?;
    let guard = cli::lock(&state)?;
    let sender = transport::Sender::new(&c, state.clone(), secret(dir.join("pairing.key"))?)?;
    let data = Shared::default();
    if let Some(root) = cx {
        let a = account(c.codex_account)?;
        let out = data.clone();
        thread::spawn(move || codex::monitor(root, a, socket, c.show_subagents, out));
    }
    if let Some(p) = c.opencode_port {
        ensure!(p > 0);
        let out = data.clone();
        thread::spawn(move || opencode::run(p, out));
    }
    if c.polza == Some(true) {
        let a = account(c.polza_account)?;
        let out = data.clone();
        thread::spawn(move || polza::run(dir, state, a, out));
    }
    sender.run(data, guard);
    Ok(())
}
fn main() {
    if let Err(error) = cli::run() {
        eprintln!("TOKN: {error}");
        std::process::exit(1)
    }
}

#[cfg(test)]
mod parity;
