use super::*;
mod monitor;
pub use monitor::monitor;
use std::{
    collections::{BTreeMap, HashMap},
    io::{BufRead, BufReader, Seek, SeekFrom},
    os::unix::net::UnixStream,
};
type Records = BTreeMap<u64, (f64, Value)>;
#[derive(Default)]
pub struct Logs {
    pub show_subagents: bool,
    files: BTreeMap<PathBuf, Log>,
    runtime_due: Option<Instant>,
    sampled: f64,
    live: HashMap<String, &'static str>,
}
#[derive(Default)]
struct Log {
    subagent: bool,
    inode: (u64, u64),
    mtime: (i64, i64),
    offset: u64,
    skipping: bool,
    quotas: Records,
    sid: Option<String>,
    turn: Option<String>,
    model: Option<String>,
    state: Option<&'static str>,
    last: f64,
    started: Option<u64>,
    ended: Option<u64>,
    outcome: Option<&'static str>,
    tokens: Option<u64>,
}
fn model(s: &str) -> String {
    if s == "codex-auto-review" {
        return s.into();
    }
    let mut pieces = s.split('-');
    let head = pieces.next().unwrap_or("");
    let digits = |s: &str| !s.is_empty() && s.bytes().all(|b| b.is_ascii_digit());
    let ok = match head {
        "codex" => true,
        "gpt" => pieces
            .next()
            .is_some_and(|x| x.split('.').count() <= 2 && x.split('.').all(digits)),
        _ => head.strip_prefix('o').is_some_and(digits),
    };
    if ok
        && s.len() <= 48
        && pieces.all(|p| {
            matches!(
                p,
                "codex" | "mini" | "nano" | "max" | "spark" | "pro" | "astra"
            )
        })
    {
        s.into()
    } else {
        "unknown".into()
    }
}
fn id(v: &Value) -> Option<String> {
    Some(alias(
        "cx",
        v.as_str()
            .filter(|s| (1..=256).contains(&s.chars().count()))?,
    ))
}
fn time_field(v: &Value, max: u64) -> Option<u64> {
    v.as_u64().filter(|n| *n > 0 && *n <= max)
}
fn stamp(v: &Value) -> Option<f64> {
    if let Some(t) = v.as_f64() {
        return Some(t);
    }
    let dt = chrono::DateTime::parse_from_rfc3339(v.as_str()?).ok()?;
    Some(dt.timestamp() as f64 + f64::from(dt.timestamp_subsec_nanos()) / 1e9)
}
fn quota(rows: &mut Records, v: &Value, t: f64, a: &str) {
    let observed = t as u64;
    if !v["limit_id"].is_null() && v["limit_id"] != "codex" {
        return;
    }
    for w in [&v["primary"], &v["secondary"]] {
        let Some(minutes) = w["window_minutes"]
            .as_u64()
            .filter(|m| (1..=35791394).contains(m))
        else {
            continue;
        };
        let Some(used) = w["used_percent"]
            .as_f64()
            .filter(|x| (0.0..=100.0).contains(x))
        else {
            continue;
        };
        let reset = if w["resets_at"].is_null() {
            w["resets_in_seconds"]
                .as_u64()
                .and_then(|d| observed.checked_add(d))
        } else {
            w["resets_at"].as_u64()
        };
        let Some(reset) = reset.filter(|r| *r > observed && *r <= i64::MAX as u64) else {
            continue;
        };
        let window = minutes * 60;
        if rows.get(&window).is_some_and(|(prev, _)| *prev > t) {
            continue;
        }
        rows.insert(window,(t,json!({"provider":"codex","account":a,"window_s":window,"used_pct":used,"observed_at":observed,"reset_at":reset})));
    }
}
impl Log {
    fn feed(&mut self, v: Value, a: &str, at: f64) {
        let Some(t) = stamp(&v["timestamp"]).filter(|n| *n > 0.0 && *n <= at) else {
            return;
        };
        let p = &v["payload"];
        if !p.is_object() {
            return;
        }
        let name = match v["type"].as_str() {
            Some("session_meta") => {
                self.subagent |= p["source"].get("subagent").is_some() || p["source"] == "subagent";
                if self.sid.is_none() {
                    self.sid = id(&p["id"])
                }
                return;
            }
            Some("turn_context") => "context",
            Some("event_msg") => p["type"].as_str().unwrap_or(""),
            _ => return,
        };
        if name == "token_count" {
            quota(&mut self.quotas, &p["rate_limits"], t, a)
        }
        if t < self.last {
            return;
        }
        let turn = id(&p["turn_id"]);
        let when = t as u64;
        match name {
            "task_started" | "turn_started" => {
                self.turn = turn;
                self.model = None;
                self.state = Some("running");
                self.started = time_field(&p["started_at"], when).or(Some(when));
                self.ended = None;
                self.outcome = None
            }
            _ if turn.is_some() && self.turn.is_some() && turn != self.turn => return,
            "context" => self.model = Some(model(p["model"].as_str().unwrap_or(""))),
            "task_complete" | "turn_complete" | "turn_aborted" => {
                let end = time_field(&p["completed_at"], when).unwrap_or(when);
                self.ended = Some(end);
                self.started = time_field(&p["started_at"], end).or(self.started);
                let failed = p["error"].is_object();
                self.state = Some(if failed { "error" } else { "idle" });
                self.outcome = Some(if failed {
                    "failed"
                } else if name == "turn_aborted" {
                    "aborted"
                } else {
                    "completed"
                });
            }
            "token_count" => {
                if let Some(n) = p["info"]["total_token_usage"]["total_tokens"]
                    .as_u64()
                    .filter(|n| *n < 1 << 53)
                {
                    self.tokens = Some(n)
                }
            }
            "user_message" | "agent_message" | "agent_reasoning" | "item_completed"
            | "patch_apply_end" | "mcp_tool_call_end" | "web_search_end" => {}
            _ => return,
        }
        self.last = t
    }
    fn read(&mut self, path: &Path, a: &str, at: f64) -> Result<()> {
        let meta = fs::symlink_metadata(path)?;
        ensure!(meta.is_file());
        // Events appended while another large file was scanned are already
        // inside this file's length boundary. Use at least its observation time.
        let at = at.max(wall_time());
        let inode = (meta.dev(), meta.ino());
        let mtime = (meta.mtime(), meta.mtime_nsec());
        if self.inode != inode
            || meta.len() < self.offset
            || (meta.len() == self.offset && self.mtime != mtime)
        {
            *self = Log {
                inode,
                ..Default::default()
            };
        }
        if meta.len() == self.offset && self.mtime == mtime {
            return Ok(());
        }
        let mut file = fs::OpenOptions::new()
            .read(true)
            .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
            .open(path)?;
        file.seek(SeekFrom::Start(self.offset))?;
        // Bound this pass even when the writer is appending continuously.
        let mut r = BufReader::with_capacity(64 * 1024, file.take(meta.len() - self.offset));
        let mut line = Vec::new();
        const MAX: u64 = 1024 * 1024;
        loop {
            line.clear();
            let n = r.by_ref().take(MAX).read_until(b'\n', &mut line)? as u64;
            if n == 0 {
                break;
            }
            if self.skipping || (n == MAX && !line.ends_with(b"\n")) {
                self.offset += n;
                self.skipping = !line.ends_with(b"\n");
                continue;
            }
            if line.ends_with(b"\n") {
                self.offset += n
            }
            // Avoid building a JSON tree for large response items and tool outputs.
            if ![b"event_msg".as_slice(), b"turn_context", b"session_meta"]
                .iter()
                .any(|tag| memchr::memmem::find(&line, tag).is_some())
            {
                continue;
            }
            if let Ok(v) = serde_json::from_slice(&line) {
                self.feed(v, a, at)
            }
        }
        self.mtime = mtime;
        Ok(())
    }
}
pub fn wire(row: &Value) -> Value {
    let mut v = Value::Object(Default::default());
    for k in ["id", "tool", "model", "state", "tokens"] {
        v[k] = row[k].clone()
    }
    v
}
fn wall_time() -> f64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_secs_f64()
}
impl Logs {
    pub fn poll(
        &mut self,
        root: &Path,
        a: &str,
        socket: Option<&Path>,
    ) -> (Vec<Value>, Vec<Value>) {
        let at = wall_time();
        self.scan(root, a, at);
        self.snapshot(socket, wall_time())
    }
    fn scan(&mut self, root: &Path, a: &str, at: f64) {
        let mut next = BTreeMap::new();
        for entry in walkdir::WalkDir::new(root)
            .follow_root_links(false)
            .sort_by_file_name()
            .into_iter()
            .flatten()
        {
            let path = entry.path();
            if !entry.file_type().is_file()
                || (entry.depth() > 0 && path.extension().is_none_or(|x| x != "jsonl"))
            {
                continue;
            }
            let mut log = self.files.remove(path).unwrap_or_default();
            if log.read(path, a, at).is_err() {
                continue;
            }
            next.insert(path.to_owned(), log);
        }
        self.files = next;
    }
    fn snapshot(&mut self, socket: Option<&Path>, at: f64) -> (Vec<Value>, Vec<Value>) {
        if let Some(path) = socket {
            if self.runtime_due.is_none_or(|t| Instant::now() >= t) {
                let known: std::collections::HashSet<_> = self
                    .files
                    .values()
                    .filter_map(|log| log.sid.as_deref())
                    .collect();
                self.sampled = at;
                self.live = if known.is_empty() {
                    HashMap::new()
                } else {
                    runtime(path, &known).unwrap_or_default()
                };
                self.runtime_due = Some(Instant::now() + Duration::from_secs(3));
            }
        } else {
            self.live.clear();
            self.runtime_due = None;
        }
        let mut latest = Records::new();
        let mut sessions = HashMap::new();
        for log in self.files.values() {
            for (&window, (stamp, row)) in &log.quotas {
                if latest.get(&window).is_none_or(|(t, _)| t < stamp) {
                    latest.insert(window, (*stamp, row.clone()));
                }
            }
            // Account quotas above are shared, even when review cards are hidden.
            if !self.show_subagents
                && (log.subagent || log.model.as_deref() == Some("codex-auto-review"))
            {
                continue;
            }
            if let Some(sid) = &log.sid {
                if !self.live.contains_key(sid) && at - log.last.floor() > 300.0 {
                    continue;
                }
                // Equal timestamps keep the first file in lexical order, like Python.
                if sessions
                    .get(sid)
                    .is_some_and(|(stamp, _)| *stamp >= log.last)
                {
                    continue;
                }
                let row = json!({"id":sid,"tool":"codex","model":log.model.as_deref().unwrap_or("unknown"),"state":log.state,"tokens":log.tokens,"started_at":log.started,"last_activity":log.last as u64,"completed_at":log.ended,"outcome":log.outcome});
                sessions.insert(sid.clone(), (log.last, row));
            }
        }
        let mut q: Vec<_> = latest
            .into_values()
            .filter(|(_, r)| r["reset_at"].as_u64().unwrap_or(0) > at as u64)
            .collect();
        q.sort_by(|x, y| y.0.total_cmp(&x.0));
        let mut active = Vec::new();
        for (sid, (last, mut row)) in sessions {
            let st = self
                .live
                .get(&sid)
                .copied()
                .filter(|_| last <= self.sampled);
            if !(0.0..=300.0).contains(&(at - (last as u64) as f64))
                && matches!(st, None | Some("idle"))
            {
                continue;
            }
            if let Some(s) = st {
                if s != "idle" || row["state"] != "error" {
                    row["state"] = json!(s)
                }
            }
            if !row["state"].is_null() {
                active.push(row)
            }
        }
        active.sort_by_key(|r| {
            (
                priority(r["state"].as_str().unwrap_or("")),
                std::cmp::Reverse(r["last_activity"].as_u64()),
                r["id"].to_string(),
            )
        });
        (q.into_iter().take(8).map(|p| p.1).collect(), active)
    }
}
fn runtime(
    path: &Path,
    known: &std::collections::HashSet<&str>,
) -> Result<HashMap<String, &'static str>> {
    use tungstenite::{Message, WebSocket};
    let deadline = Instant::now() + Duration::from_secs(3);
    let stream = UnixStream::connect(path)?;
    stream.set_read_timeout(Some(Duration::from_secs(2)))?;
    stream.set_write_timeout(Some(Duration::from_secs(2)))?;
    let (mut ws, _) =
        tungstenite::client("ws://localhost/", stream).map_err(|_| anyhow::anyhow!("socket"))?;
    let rpc =
        |ws: &mut WebSocket<UnixStream>, n: usize, method: &str, params: Value| -> Result<Value> {
            ws.send(Message::text(
                json!({"id":n,"method":method,"params":params}).to_string(),
            ))?;
            loop {
                let left = deadline
                    .checked_duration_since(Instant::now())
                    .context("timeout")?;
                ws.get_ref().set_read_timeout(Some(left))?;
                let msg = ws.read()?;
                if msg.is_close() {
                    anyhow::bail!("closed")
                }
                if !msg.is_text() {
                    continue;
                }
                let v: Value = serde_json::from_str(msg.to_text()?)?;
                if v["id"] == n && v.get("method").is_none() {
                    return Ok(v["result"].clone());
                }
            }
        };
    rpc(
        &mut ws,
        1,
        "initialize",
        json!({"clientInfo":{"name":"tokn","version":"1"}}),
    )?;
    ws.send(Message::text(
        json!({"method":"initialized","params":{}}).to_string(),
    ))?;
    let list = rpc(&mut ws, 2, "thread/loaded/list", json!({"limit":100}))?;
    let mut out = HashMap::new();
    for (i, raw) in list["data"]
        .as_array()
        .context("list")?
        .iter()
        .take(100)
        .enumerate()
    {
        let Some(sid) = id(raw).filter(|s| known.contains(s.as_str())) else {
            continue;
        };
        let v = rpc(&mut ws, i + 3, "thread/read", json!({"threadId":raw}))?;
        let t = &v["thread"];
        if t["id"] != *raw {
            continue;
        }
        let s = &t["status"];
        let state = match s["type"].as_str() {
            Some("active")
                if s["activeFlags"]
                    .as_array()
                    .is_some_and(|a| a.iter().any(|v| v == "waitingOnApproval")) =>
            {
                "permission"
            }
            Some("active") => "running",
            Some("idle") => "idle",
            Some("systemError") => "error",
            _ => continue,
        };
        out.insert(sid, state);
    }
    Ok(out)
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn model_and_review_visibility() {
        assert_eq!(model("gpt-6.3-astra"), "gpt-6.3-astra");
        assert_eq!(model("gpt-6.3-private"), "unknown");
        assert_eq!(model("codex-auto-review"), "codex-auto-review");
        let mut logs = Logs::default();
        for (i, name) in ["gpt-6.3-astra", "codex-auto-review", "gpt-5.3-codex"]
            .iter()
            .enumerate()
        {
            let mut log = Log::default();
            let source = if i == 2 {
                json!({"subagent":"review"})
            } else {
                json!("cli")
            };
            log.feed(json!({"timestamp":10,"type":"session_meta","payload":{"id":i.to_string(),"source":source}}),"main",20.);
            log.feed(
                json!({"timestamp":11,"type":"event_msg","payload":{"type":"task_started"}}),
                "main",
                20.,
            );
            log.feed(
                json!({"timestamp":12,"type":"turn_context","payload":{"model":name}}),
                "main",
                20.,
            );
            if i == 2 {
                log.feed(json!({"timestamp":13,"type":"event_msg","payload":{"type":"token_count","rate_limits":{"primary":{"used_percent":70,"window_minutes":300,"resets_at":100}}}}),"main",20.);
            }
            logs.files.insert(PathBuf::from(i.to_string()), log);
        }
        let (q, rows) = logs.snapshot(None, 20.);
        assert_eq!(q.len(), 1);
        assert_eq!(rows.len(), 1);
        assert_eq!(rows[0]["model"], "gpt-6.3-astra");
        logs.show_subagents = true;
        assert_eq!(logs.snapshot(None, 20.).1.len(), 3);
    }

    #[test]
    fn append_partial_and_rotate() -> Result<()> {
        let d = tempfile::tempdir()?;
        let p = d.path().join("a.jsonl");
        let mut logs = Logs::default();
        let t = now() - 5;
        let limits = json!({"timestamp":t,"type":"event_msg","payload":{"type":"token_count","rate_limits":{"primary":{"used_percent":38.5,"window_minutes":300,"resets_in_seconds":90},"secondary":{"used_percent":1,"window_minutes":10080,"resets_at":t+300}}}});
        let mut f = fs::File::create(&p)?;
        writeln!(f, "broken")?;
        writeln!(
            f,
            "{}",
            json!({"timestamp":t,"type":"session_meta","payload":{"id":"private"}})
        )?;
        writeln!(
            f,
            "{}",
            json!({"timestamp":t,"type":"event_msg","payload":{"type":"task_started"}})
        )?;
        writeln!(
            f,
            "{}",
            json!({"timestamp":t,"type":"turn_context","payload":{"model":"gpt-5.3-codex"}})
        )?;
        let s = limits.to_string();
        write!(f, "{}", &s[..40])?;
        assert!(logs.poll(d.path(), "main", None).0.is_empty());
        writeln!(f, "{}", &s[40..])?;
        let (q, a) = logs.poll(d.path(), "main", None);
        assert_eq!(q.len(), 2);
        assert_eq!(q[0]["reset_at"], t + 90);
        assert_eq!(q[0]["used_pct"], 38.5);
        assert_eq!(a[0]["state"], "running");
        assert_eq!(a[0]["model"], "gpt-5.3-codex");
        assert!(!wire(&a[0]).to_string().contains("private"));
        writeln!(
            f,
            "{}",
            json!({"timestamp":t+1,"type":"event_msg","payload":{"type":"task_complete"}})
        )?;
        assert_eq!(logs.poll(d.path(), "main", None).1[0]["state"], "idle");
        fs::write(&p, b"")?;
        assert_eq!(logs.poll(d.path(), "main", None), (vec![], vec![]));
        Ok(())
    }
    #[test]
    fn sanitize() {
        assert_eq!(model("custom-project"), "unknown");
        assert!(id(&json!("я".repeat(256))).is_some());
        assert!(id(&json!("я".repeat(257))).is_none());
        assert_eq!(stamp(&json!("2027-01-15T08:00:00Z")), Some(1800000000.0));
    }
}
#[test]
fn local_status_only_for_known_threads() -> Result<()> {
    use std::os::unix::net::UnixListener;
    let dir = tempfile::tempdir()?;
    let socket = dir.path().join("test.sock");
    let listener = UnixListener::bind(&socket)?;
    let handler = thread::spawn(move || {
        let mut ws = tungstenite::accept(listener.accept().unwrap().0).unwrap();
        for (method, result) in [
            ("initialize", json!({})),
            ("initialized", Value::Null),
            ("thread/loaded/list", json!({"data":["unknown","local"]})),
            (
                "thread/read",
                json!({"thread":{"id":"local","status":{"type":"active","activeFlags":["waitingOnApproval"]}}}),
            ),
        ] {
            let req: Value = serde_json::from_str(ws.read().unwrap().to_text().unwrap()).unwrap();
            assert_eq!(req["method"], method);
            if method == "thread/read" {
                assert_eq!(req["params"]["threadId"], "local")
            }
            if !result.is_null() {
                ws.send(tungstenite::Message::text(
                    json!({"id":req["id"],"result":result}).to_string(),
                ))
                .unwrap();
            }
        }
    });
    let sid = alias("cx", "local");
    let states = runtime(&socket, &std::collections::HashSet::from([sid.as_str()]))?;
    handler.join().unwrap();
    assert_eq!(states[&sid], "permission");
    Ok(())
}
