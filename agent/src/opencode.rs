use super::*;
use std::{
    collections::HashSet,
    io::{BufRead, BufReader},
};
const TYPES:&str="session.execution.started session.step.started session.execution.succeeded session.execution.interrupted session.execution.failed session.idle session.status permission.asked permission.replied session.deleted session.model.selected session.usage.updated";
#[derive(Default)]
struct Stream(Vec<Session>);
struct Session {
    id: String,
    model: &'static str,
    state: &'static str,
    pending: HashSet<String>,
    tokens: Option<u64>,
}
impl Session {
    fn status(&self) -> &str {
        if self.pending.is_empty() {
            self.state
        } else {
            "permission"
        }
    }
}
fn family(v: &Value) -> &'static str {
    let label = v
        .as_str()
        .unwrap_or("")
        .rsplit('/')
        .next()
        .unwrap_or("")
        .to_ascii_lowercase();
    [
        "qwen", "gpt", "claude", "gemini", "deepseek", "llama", "mistral",
    ]
    .into_iter()
    .find(|f| {
        label.strip_prefix(*f).is_some_and(|s| {
            s.is_empty() || s.starts_with(['-', '.', ':']) || s.as_bytes()[0].is_ascii_digit()
        })
    })
    .unwrap_or("unknown")
}
fn total(v: &Value) -> Option<u64> {
    let n = if let Some(t) = v.get("total") {
        t.as_u64()?
    } else {
        [
            &v["input"],
            &v["output"],
            &v["reasoning"],
            &v["cache"]["read"],
            &v["cache"]["write"],
        ]
        .into_iter()
        .try_fold(0u64, |sum, t| sum.checked_add(t.as_u64()?))?
    };
    (n < 1 << 53).then_some(n)
}
fn ident(v: &Value) -> Option<&str> {
    v.as_str()
        .filter(|s| !s.is_empty() && s.chars().take(257).count() <= 256)
}
impl Stream {
    fn feed(&mut self, v: &Value) -> Option<()> {
        let e = v.get("payload").unwrap_or(v);
        let kind = e["type"].as_str()?;
        let d = e.get("data").unwrap_or(&e["properties"]);
        let info = &d["info"];
        let raw = match &d["sessionID"] {
            v if v.is_null() || v == "" => ident(
                &info[if kind == "message.updated" {
                    "sessionID"
                } else {
                    "id"
                }],
            ),
            v => ident(v),
        }?;
        let id = alias("oc", raw);
        let pos = self.0.iter().position(|s| s.id == id);
        let state = match kind {
            "session.deleted" => {
                self.0.remove(pos?);
                return Some(());
            }
            "session.status" => match d["status"]["type"].as_str()? {
                "busy" | "retry" => Some("running"),
                "idle" => Some("idle"),
                _ => return None,
            },
            "session.execution.started" | "session.step.started" => Some("running"),
            "session.execution.succeeded" | "session.execution.interrupted" | "session.idle" => {
                Some("idle")
            }
            "session.execution.failed" | "session.error" => Some("error"),
            "permission.asked" => {
                ident(&d["id"])?;
                Some("running")
            }
            "permission.replied" => {
                pos?;
                ident(&d["requestID"])?;
                None
            }
            "message.updated" if info["role"] == "assistant" => None,
            "session.updated" | "session.model.selected" | "session.usage.updated" => None,
            _ => return None,
        };
        let mut s = pos.map(|p| self.0.remove(p)).unwrap_or_else(|| Session {
            id,
            model: "unknown",
            state: "idle",
            pending: HashSet::new(),
            tokens: None,
        });
        if let Some(st) = state {
            s.state = st;
            if st != "running" {
                s.pending.clear()
            }
        }
        match kind {
            "permission.asked" => {
                s.pending.insert(alias("req", ident(&d["id"])?));
            }
            "permission.replied" => {
                s.pending.remove(&alias("req", ident(&d["requestID"])?));
            }
            "session.step.started" | "session.model.selected" => {
                s.model = family(&d["model"]["id"])
            }
            "message.updated" => s.model = family(&info["modelID"]),
            "session.usage.updated" => s.tokens = total(&d["tokens"]),
            "session.updated" if info.get("tokens").is_some() => s.tokens = total(&info["tokens"]),
            _ => {}
        }
        self.0.insert(0, s);
        self.0.sort_by_key(|s| priority(s.status()));
        self.0.truncate(32);
        Some(())
    }
    fn rows(&self) -> Vec<Value> {
        self.0.iter().take(6).map(|s|json!({"id":s.id,"tool":"opencode","state":s.status(),"model":s.model,"tokens":s.tokens})).collect()
    }
}
fn listen(port: u16, out: &Shared) -> Result<u64> {
    let types = TYPES.split_whitespace().collect::<Vec<_>>().join("&types=");
    for route in [format!("/api/event?types={types}"), "/global/event".into()] {
        let r = ureq::AgentBuilder::new()
            .redirects(0)
            .timeout_read(Duration::from_secs(45))
            .build()
            .get(&format!("http://127.0.0.1:{port}{route}"))
            .set("Accept", "text/event-stream")
            .call();
        let r = match r {
            Err(ureq::Error::Status(404, _)) => continue,
            Err(ureq::Error::Status(401, _)) => {
                eprintln!("OpenCode: нужен вход");
                return Ok(60);
            }
            Err(ureq::Error::Status(429, r)) => {
                return Ok(r
                    .header("Retry-After")
                    .filter(|s| s.len() <= 9 && s.bytes().all(|c| c.is_ascii_digit()))
                    .and_then(|v| v.parse().ok())
                    .unwrap_or(60))
            }
            _ => r?,
        };
        if r.status() != 200 {
            return Ok(0);
        }
        if !r.content_type().eq_ignore_ascii_case("text/event-stream") {
            continue;
        }
        let mut reader = BufReader::new(r.into_reader());
        let mut stream = Stream::default();
        let (mut event, mut line) = (Vec::new(), Vec::new());
        loop {
            line.clear();
            let n = reader.by_ref().take(262145).read_until(b'\n', &mut line)?;
            if n == 0 {
                return Ok(0);
            }
            ensure!(event.len() + n <= 262144);
            if let Some(s) = line.strip_prefix(b"data:") {
                event.extend_from_slice(s)
            } else if matches!(line.as_slice(), b"\n" | b"\r\n") && !event.is_empty() {
                if let Ok(v) = serde_json::from_slice(&event) {
                    if stream.feed(&v).is_some() {
                        out.lock().unwrap().oc = stream.rows()
                    }
                }
                event.clear()
            }
        }
    }
    Ok(0)
}
pub fn run(port: u16, out: Shared) {
    let mut delay = 1;
    loop {
        let start = Instant::now();
        let wait = listen(port, &out).unwrap_or_default();
        out.lock().unwrap().oc.clear();
        if start.elapsed().as_secs() > 30 {
            delay = 1
        }
        sleep(delay.max(wait));
        delay = (delay * 2).min(60)
    }
}
#[test]
fn events() {
    let mut s = Stream::default();
    for (kind, d) in [
        ("session.step.started", json!({"model":{"id":"a/Qwen3"}})),
        ("permission.asked", json!({"id":"a"})),
        ("session.usage.updated", json!({"tokens":{"total":34}})),
    ] {
        let mut v = json!({"type":kind,"data":d});
        v["data"]["sessionID"] = json!("private");
        s.feed(&v);
    }
    let row = s.rows().remove(0);
    assert_eq!(row["model"], "qwen");
    assert_eq!(row["tokens"], 34);
    assert_eq!(row["state"], "permission");
    assert!(!row.to_string().contains("private"));
    s.feed(&json!({"type":"permission.replied","data":{"sessionID":"private","requestID":"a"}}));
    assert_eq!(s.rows()[0]["state"], "running");
}
#[test]
fn local_stream() -> Result<()> {
    let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
    let port = listener.local_addr()?.port();
    let server = thread::spawn(move || {
        let (mut c, _) = listener.accept().unwrap();
        let mut request = String::new();
        let mut reader = BufReader::new(&c);
        while !request.ends_with("\r\n\r\n") {
            assert!(reader.read_line(&mut request).unwrap() > 0)
        }
        let event = json!({"type":"permission.asked","data":{"id":"req","sessionID":"s1"}});
        let body = format!("data: {event}\n\n");
        write!(c,"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: {}\r\n\r\n{body}",body.len()).unwrap();
    });
    let data = Shared::default();
    listen(port, &data)?;
    server.join().unwrap();
    assert_eq!(data.lock().unwrap().oc[0]["state"], "permission");
    Ok(())
}

#[test]
fn http_errors_and_legacy_stream() -> Result<()> {
    for (status, wait) in [(401, 60), (429, 315), (404, 0)] {
        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let port = listener.local_addr()?.port();
        let server = thread::spawn(move || {
            for path in ["/api/event?", "/global/event"] {
                let (mut c, _) = listener.accept().unwrap();
                let mut request = String::new();
                let mut reader = BufReader::new(&c);
                while !request.ends_with("\r\n\r\n") {
                    assert!(reader.read_line(&mut request).unwrap() > 0);
                }
                assert!(request.starts_with(&format!("GET {path}")));
                if path == "/global/event" {
                    let event = json!({"payload":{"type":"message.updated","properties":{"info":{"role":"assistant","sessionID":"s","modelID":"a/Qwen3"}}}});
                    write!(c,"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream; charset=utf-8\r\nConnection: close\r\n\r\n").unwrap();
                    c.write_all(b"data: \xff\n\n").unwrap();
                    write!(c, "data: {event}\r\n\r\n").unwrap();
                } else {
                    write!(
                        c,
                        "HTTP/1.1 {status} Error\r\nRetry-After: 315\r\nContent-Length: 0\r\n\r\n"
                    )
                    .unwrap();
                    if status != 404 {
                        break;
                    }
                }
            }
        });
        let data = Shared::default();
        assert_eq!(listen(port, &data)?, wait);
        server.join().unwrap();
        let d = data.lock().unwrap();
        if status == 404 {
            assert_eq!(d.oc[0]["model"], "qwen");
        } else {
            assert!(d.oc.is_empty());
        }
    }
    Ok(())
}

#[test]
fn malformed_ids_and_pending_requests() {
    let mut stream = Stream::default();
    stream.feed(&json!({"type":"session.status","data":{"status":{"type":"busy"},"sessionID":true,"info":{"id":"other"}}}));
    assert!(stream.rows().is_empty());
    let id = "я".repeat(256);
    for req in ["first", "second"] {
        stream.feed(&json!({"type":"permission.asked","data":{"sessionID":id,"id":req}}));
    }
    stream.feed(&json!({"type":"permission.replied","data":{"sessionID":id,"requestID":"first"}}));
    assert_eq!(stream.rows()[0]["state"], "permission");
    stream.feed(&json!({"type":"session.idle","data":{"sessionID":id}}));
    assert_eq!(stream.rows()[0]["state"], "idle");
    stream.feed(&json!({"type":"session.deleted","data":{"sessionID":id}}));
    assert!(stream.rows().is_empty());
}
