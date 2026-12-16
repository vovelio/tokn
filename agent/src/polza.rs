use super::*;
fn money(v: &Value) -> Result<i64> {
    let raw = if v.is_number() {
        v.to_string()
    } else {
        v.as_str().context("amount")?.to_owned()
    };
    let s = raw.strip_prefix('-').unwrap_or(&raw);
    let (whole, frac) = s.split_once('.').unwrap_or((s, ""));
    ensure!(
        (1..=16).contains(&whole.len())
            && frac.len() <= 8
            && (!s.contains('.') || !frac.is_empty())
            && whole
                .bytes()
                .chain(frac.bytes())
                .all(|b| b.is_ascii_digit())
    );
    let fraction = format!("{frac:0<3}");
    let amount = whole.parse::<i64>()? * 100
        + fraction[..2].parse::<i64>()?
        + i64::from(fraction.as_bytes()[2] >= b'5');
    Ok(if raw.starts_with('-') {
        -amount
    } else {
        amount
    })
}
fn balance(v: &Value, a: &str) -> Result<Value> {
    let t = match v.get("updatedAt") {
        Some(s) => chrono::DateTime::parse_from_rfc3339(s.as_str().context("time")?)?
            .timestamp()
            .try_into()?,
        None => now(),
    };
    Ok(
        json!({"provider":"polza","account":a,"available_kopecks":money(&v["available"])?,"observed_at":t}),
    )
}
fn retry_delay(header: Option<&str>, clock: SystemTime) -> u64 {
    header
        .and_then(|s| {
            let s = s.trim();
            if (1..=18).contains(&s.len()) && s.bytes().all(|b| b.is_ascii_digit()) {
                return s.parse().ok();
            }
            let wait = httpdate::parse_http_date(s)
                .ok()?
                .duration_since(clock)
                .unwrap_or_default();
            Some(wait.as_secs() + u64::from(wait.subsec_nanos() != 0))
        })
        .unwrap_or(120)
        .max(60)
}

fn get(key: &str, path: &str) -> Result<(u16, u64, Value)> {
    let r = ureq::AgentBuilder::new()
        .redirects(0)
        .timeout(Duration::from_secs(5))
        .build()
        .get(&format!("https://polza.ai{path}"))
        .set("Authorization", &format!("Bearer {key}"))
        .call();
    match r {
        Ok(r) if r.status() == 200 => Ok((200, 60, read_json(r, 16384)?)),
        Err(ureq::Error::Status(code, r)) => Ok((
            code,
            retry_delay(r.header("Retry-After"), SystemTime::now()),
            Value::Null,
        )),
        _ => anyhow::bail!("unavailable"),
    }
}
fn usage(v: &Value) -> Result<Value> {
    Ok(
        json!({"daily":money(&v["usage_daily"])?,"weekly":money(&v["usage_weekly"])?,"monthly":money(&v["usage_monthly"])?,"total":money(&v["usage"])?}),
    )
}
fn empty_stats() -> Value {
    json!({"status":"Нет данных", "key_usage_kopecks":{}, "usage_observed_at":null,
           "observed_at":null, "organization_spent_kopecks":null})
}

fn poll(
    a: &str,
    data: &Shared,
    stats: &mut Value,
    due: &mut Instant,
    mut fetch: impl FnMut(&str) -> Result<(u16, u64, Value)>,
) -> u64 {
    let mut response = fetch("/api/v2/balance");
    stats["status"] = json!("Нет данных");
    if let Ok((200, _, v)) = &response {
        if let Ok(b) = balance(v, a) {
            stats["observed_at"] = b["observed_at"].clone();
            stats["organization_spent_kopecks"] = json!(money(&v["spentAmount"]).ok());
            data.lock().unwrap().balance = Some(b);
            stats["status"] = json!("ok");
            if Instant::now() >= *due {
                *due = Instant::now() + Duration::from_secs(300);
                response = fetch("/api/v1/key");
                stats["key_usage_kopecks"] = json!({});
                stats["usage_observed_at"] = Value::Null;
                if let Ok((200, _, v)) = &response {
                    if let Ok(summary) = usage(v) {
                        stats["key_usage_kopecks"] = summary;
                        stats["usage_observed_at"] = json!(now());
                    }
                }
            }
        }
    }
    match response {
        Ok((401, _, _)) => {
            data.lock().unwrap().balance = None;
            *stats = empty_stats();
            stats["status"] = json!("Нужен вход");
            0
        }
        Ok((429, delay, _)) => {
            stats["status"] = json!("Слишком много запросов");
            delay
        }
        _ => 60,
    }
}

fn save_changed(path: &Path, stats: &Value, saved: &mut Option<Value>) -> Result<()> {
    if saved.as_ref() != Some(stats) || !path.exists() {
        save(path, stats)?;
        *saved = Some(stats.clone());
    }
    Ok(())
}

pub fn run(dir: PathBuf, state: PathBuf, a: String, data: Shared) {
    let key = loop {
        if let Ok(bytes) = secret(dir.join("polza.key")) {
            if let Ok(s) = String::from_utf8(bytes) {
                if !s.trim().is_empty() && s.trim().bytes().all(|c| c.is_ascii_graphic()) {
                    break s.trim().to_owned();
                }
            }
        }
        eprintln!("Polza: check polza.key");
        sleep(60)
    };
    let mut due = Instant::now();
    let mut stats = empty_stats();
    let mut saved = None;
    loop {
        let delay = poll(&a, &data, &mut stats, &mut due, |path| get(&key, path));
        if save_changed(&state.join("polza.json"), &stats, &mut saved).is_err() {
            eprintln!("Polza: cannot save stats")
        }
        if delay == 0 {
            return;
        }
        sleep(delay)
    }
}
#[test]
fn amounts() {
    assert_eq!(money(&json!("12.345")).unwrap(), 1235);
    assert_eq!(money(&json!("-0.005")).unwrap(), -1);
    assert!(money(&json!("x")).is_err());
    let b = balance(
        &json!({"amount":"999","available":"1.20","updatedAt":"2026-01-01T00:00:00Z"}),
        "main",
    )
    .unwrap();
    assert_eq!(b["available_kopecks"], 120);
    assert!(b.get("amount").is_none());
}

#[test]
fn separate_observations_and_backoff() {
    let data = Shared::default();
    let mut stats = empty_stats();
    let mut due = Instant::now();
    let observed = json!({"amount":"900", "available":"847.20", "spentAmount":"1.005",
                          "updatedAt":"2026-01-01T03:00:00+03:00"});
    let delay = poll("main", &data, &mut stats, &mut due, |path| {
        let v = match path {
            "/api/v2/balance" => observed.clone(),
            "/api/v1/key" => json!({"usage":15.5,"usage_daily":0.1,"usage_weekly":1,
                                  "usage_monthly":3.4,"creator_user_id":"private"}),
            _ => panic!(),
        };
        Ok((200, 60, v))
    });
    assert_eq!(delay, 60);
    assert_eq!(stats["organization_spent_kopecks"], 101);
    assert_eq!(stats["observed_at"], 1767225600);
    assert_eq!(
        stats["key_usage_kopecks"],
        json!({"daily":10,"weekly":100,"monthly":340,"total":1550})
    );
    assert!(stats["usage_observed_at"].is_u64());
    assert!(!stats.to_string().contains("private"));
    let wire = data.lock().unwrap().balance.clone().unwrap();
    assert_eq!(
        wire,
        json!({"provider":"polza","account":"main","available_kopecks":84720,"observed_at":1767225600})
    );
    stats["usage_observed_at"] = json!(1);
    let delay = poll("main", &data, &mut stats, &mut due, |path| {
        assert_eq!(path, "/api/v2/balance");
        Ok((429, 321, Value::Null))
    });
    assert_eq!(delay, 321);
    assert_eq!(stats["usage_observed_at"], 1);
    assert_eq!(data.lock().unwrap().balance, Some(wire));
    due = Instant::now();
    let delay = poll("main", &data, &mut stats, &mut due, |path| {
        if path == "/api/v2/balance" {
            Ok((200, 60, observed.clone()))
        } else {
            Ok((401, 60, Value::Null))
        }
    });
    assert_eq!(delay, 0);
    assert_eq!(stats["status"], "Нужен вход");
    assert!(stats["usage_observed_at"].is_null());
    assert_eq!(stats["key_usage_kopecks"], json!({}));
    assert!(data.lock().unwrap().balance.is_none());
}

#[test]
fn retry_after() {
    let clock = UNIX_EPOCH + Duration::from_secs(1800000001);
    for (raw, expected) in [
        ("300", 300),
        ("0", 60),
        ("bad", 120),
        ("Fri, 15 Jan 2027 08:05:01 GMT", 300),
        ("Fri, 15 Jan 2027 08:00:00 GMT", 60),
        ("18446744073709551615", 120),
    ] {
        assert_eq!(retry_delay(Some(raw), clock), expected);
    }
}

#[test]
fn unchanged_stats_do_not_replace_file() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let path = dir.path().join("polza.json");
    let mut saved = None;
    let mut stats = empty_stats();
    save_changed(&path, &stats, &mut saved)?;
    let first = fs::metadata(&path)?.ino();
    save_changed(&path, &stats, &mut saved)?;
    assert_eq!(fs::metadata(&path)?.ino(), first);
    stats["status"] = json!("ok");
    save_changed(&path, &stats, &mut saved)?;
    assert_ne!(fs::metadata(&path)?.ino(), first);
    Ok(())
}
