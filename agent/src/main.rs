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
fn run() -> Result<()> {
    let args = std::env::args().skip(1).collect::<Vec<_>>();
    ensure!(args.len() <= 1);
    let cmd = args.first().map(String::as_str).unwrap_or("");
    if matches!(cmd, "--help" | "-h") {
        println!("tokn [--stats | --activity | --version]");
        return Ok(());
    }
    if cmd == "--version" {
        println!("tokn {}", env!("CARGO_PKG_VERSION"));
        return Ok(());
    }
    let home = PathBuf::from(std::env::var_os("HOME").context("HOME")?);
    let expand = |p: PathBuf| match p.strip_prefix("~") {
        Ok(s) => home.join(s),
        Err(_) => p,
    };
    let dir = home.join(".config/tokn");
    let state = home.join(".local/state/tokn");
    if cmd == "--stats" {
        println!("{}", fs::read_to_string(state.join("polza.json"))?);
        return Ok(());
    }
    ensure!(cmd.is_empty() || cmd == "--activity");
    let mut c: Config = serde_json::from_slice(&fs::read(dir.join("config.json"))?)?;
    let cx = c.codex_dir.take().map(expand);
    let socket = c.codex_socket.take().map(expand);
    let mut logs = codex::Logs::default();
    if cmd == "--activity" {
        let (_, a) = logs.poll(&cx.context("codex_dir")?, "main", socket.as_deref());
        println!("{}", serde_json::to_string_pretty(&a)?);
        return Ok(());
    }
    fs::DirBuilder::new()
        .mode(0o700)
        .recursive(true)
        .create(&state)?;
    let sender = transport::Sender::new(&c, state.clone(), secret(dir.join("pairing.key"))?)?;
    let data = Shared::default();
    if let Some(root) = cx {
        let a = account(c.codex_account)?;
        let out = data.clone();
        thread::spawn(move || loop {
            let (q, rows) = logs.poll(&root, &a, socket.as_deref());
            {
                let mut d = out.lock().unwrap();
                d.quotas = q;
                d.cx = rows.iter().take(6).map(codex::wire).collect();
            }
            sleep(5)
        });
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
    sender.run(data);
    Ok(())
}
fn main() {
    if run().is_err() {
        eprintln!("TOKN: check arguments, configuration, file permissions and local state");
        std::process::exit(1)
    }
}
