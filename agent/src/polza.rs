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
        Err(ureq::Error::Status(code, r)) => {
            let wait = r
                .header("Retry-After")
                .and_then(|s| {
                    s.parse::<u64>().ok().or_else(|| {
                        httpdate::parse_http_date(s)
                            .ok()?
                            .duration_since(SystemTime::now())
                            .ok()
                            .map(|d| d.as_secs())
                    })
                })
                .unwrap_or(120);
            Ok((code, wait.max(60), Value::Null))
        }
        _ => anyhow::bail!("unavailable"),
    }
}
fn usage(v: &Value) -> Result<Value> {
    Ok(
        json!({"daily":money(&v["usage_daily"])?,"weekly":money(&v["usage_weekly"])?,"monthly":money(&v["usage_monthly"])?,"total":money(&v["usage"])?}),
    )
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
    let mut stats = json!({"status":"Нет данных","key_usage_kopecks":{},"observed_at":null,"organization_spent_kopecks":null});
    loop {
        let mut response = get(&key, "/api/v2/balance");
        stats["status"] = json!("Нет данных");
        if let Ok((200, _, v)) = &response {
            if let Ok(b) = balance(v, &a) {
                stats["observed_at"] = b["observed_at"].clone();
                stats["organization_spent_kopecks"] = json!(money(&v["spentAmount"]).ok());
                data.lock().unwrap().balance = Some(b);
                stats["status"] = json!("ok");
                if Instant::now() >= due {
                    due = Instant::now() + Duration::from_secs(300);
                    response = get(&key, "/api/v1/key");
                    stats["key_usage_kopecks"] = response
                        .as_ref()
                        .ok()
                        .and_then(|(_, _, v)| usage(v).ok())
                        .unwrap_or(json!({}));
                }
            }
        }
        let delay = match response {
            Ok((401, _, _)) => {
                data.lock().unwrap().balance = None;
                stats = json!({"status":"Нужен вход","key_usage_kopecks":{},"observed_at":null,"organization_spent_kopecks":null});
                0
            }
            Ok((429, delay, _)) => {
                stats["status"] = json!("Слишком много запросов");
                delay
            }
            _ => 60,
        };
        if save(&state.join("polza.json"), &stats).is_err() {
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
