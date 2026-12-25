use super::*;
use std::os::unix::fs::FileTypeExt;

const HELP: &str = "tokn [status | doctor | activity | stats | version]
  без команды   запустить агент
  status        состояние процесса и включённые источники
  doctor        проверить настройки и найти доступные клиенты
  activity      последние задачи Codex
  stats         расходы Polza.ai в рублях
  version       версия агента
  --activity, --stats    прежний вывод JSON
  --version, -h, --help";

pub fn expand(home: &Path, path: &Path) -> PathBuf {
    path.strip_prefix("~")
        .map_or_else(|_| path.to_owned(), |p| home.join(p))
}

fn config(home: &Path) -> Result<Config> {
    Ok(serde_json::from_slice(&fs::read(
        home.join(".config/tokn/config.json"),
    )?)?)
}

fn clients(name: &str) -> bool {
    std::env::var_os("PATH").is_some_and(|paths| {
        std::env::split_paths(&paths).any(|p| {
            p.is_absolute()
                && p.join(name)
                    .metadata()
                    .is_ok_and(|m| m.is_file() && m.mode() & 0o111 != 0)
        })
    })
}

fn yes(b: bool) -> &'static str {
    if b {
        "да"
    } else {
        "нет"
    }
}

// Inspect only metadata, never open a credential in an informational command.
fn private(path: &Path, pairing: bool) -> bool {
    path.symlink_metadata().is_ok_and(|m| {
        m.is_file()
            && m.uid() == unsafe { libc::getuid() }
            && m.mode() & 0o077 == 0
            && if pairing {
                m.len() == 32
            } else {
                (1..=4096).contains(&m.len())
            }
    })
}

fn doctor(home: &Path) -> Result<()> {
    let dir = home.join(".config/tokn");
    let logs = std::env::var_os("CODEX_HOME")
        .map(PathBuf::from)
        .unwrap_or_else(|| home.join(".codex"))
        .join("sessions");
    println!(
        "Codex CLI в PATH — {}. Каталог сессий — {}.",
        yes(clients("codex")),
        yes(logs.is_dir())
    );
    println!(
        "OpenCode в PATH — {}. Доступность сервера не проверялась.",
        yes(clients("opencode"))
    );
    println!("Для включения укажите codex_dir или opencode_port в config.json.");
    println!(
        "Пользовательский unit systemd установлен — {}",
        yes(home.join(".config/systemd/user/tokn.service").is_file())
    );
    let mut ok = true;
    let mut check = |success: bool, label: &str| {
        ok &= success;
        println!("[{}] {label}", if success { "OK" } else { "!" });
    };
    let config = config(home);
    check(
        config.is_ok(),
        "~/.config/tokn/config.json · файл и типы полей",
    );
    check(
        private(&dir.join("pairing.key"), true),
        "pairing.key · владелец, закрытые права и 32 байта",
    );
    if let Ok(c) = config {
        check(
            transport::endpoint(&c).is_ok(),
            "source (desktop/laptop), host и port",
        );
        if let Some(p) = &c.codex_dir {
            let path = expand(home, p);
            check(
                path.symlink_metadata()
                    .is_ok_and(|m| m.is_file() || m.is_dir()),
                "codex_dir · файл или каталог без симлинка",
            );
            check(
                account(c.codex_account).is_ok(),
                "codex_account · псевдоним",
            );
        }
        if let Some(p) = &c.codex_socket {
            check(
                c.codex_dir.is_some()
                    && expand(home, p)
                        .symlink_metadata()
                        .is_ok_and(|m| m.file_type().is_socket()),
                "codex_socket · Unix-сокет при включённом Codex",
            );
        }
        if let Some(port) = c.opencode_port {
            check(port > 0, "opencode_port · от 1 до 65535");
        }
        if c.polza == Some(true) {
            check(
                private(&dir.join("polza.key"), false),
                "polza.key · владелец, закрытые права и размер",
            );
            check(
                account(c.polza_account).is_ok(),
                "polza_account · псевдоним",
            );
        }
    }
    ensure!(ok, "Исправьте пункты с отметкой [!].");
    Ok(())
}

pub fn lock(state: &Path) -> Result<fs::File> {
    let f = fs::OpenOptions::new()
        .create(true)
        .write(true)
        .truncate(false)
        .mode(0o600)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(state.join("agent.lock"))?;
    let meta = f.metadata()?;
    ensure!(meta.is_file() && meta.nlink() == 1 && meta.uid() == unsafe { libc::getuid() });
    f.try_lock()
        .context("Агент уже запущен или файл блокировки недоступен")?;
    f.set_len(0)?;
    Ok(f)
}

fn status(home: &Path) -> Result<()> {
    let path = home.join(".local/state/tokn/agent.lock");
    let mut delivery = None;
    let running = match fs::OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(path)
    {
        Ok(mut f) => match f.try_lock_shared() {
            Err(fs::TryLockError::WouldBlock) => {
                let mut flag = [0];
                if f.read(&mut flag)? == 1 {
                    delivery = Some(flag[0]);
                }
                true
            }
            Err(fs::TryLockError::Error(e)) => return Err(e.into()),
            Ok(()) => false,
        },
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => false,
        Err(e) => return Err(e.into()),
    };
    println!(
        "Агент — {}",
        if running {
            "запущен"
        } else {
            "остановлен"
        }
    );
    if running {
        println!(
            "Последняя отправка — {}",
            match delivery {
                Some(b'1') => "принята",
                Some(b'0') => "ошибка",
                _ => "ожидание",
            }
        );
    }
    let c = config(home).context("Настройте config.json. Выполните tokn doctor.")?;
    transport::endpoint(&c).context("Проверьте source, host и port через tokn doctor.")?;
    println!("Источник — {}", c.source);
    println!(
        "Включено в config.json\n  Codex — {}\n  OpenCode — {}\n  Polza.ai — {}",
        yes(c.codex_dir.is_some()),
        yes(c.opencode_port.is_some()),
        yes(c.polza == Some(true))
    );
    Ok(())
}

fn rub(v: &Value) -> String {
    let Some(n) = v.as_i64() else {
        return "нет данных".into();
    };
    let a = n.unsigned_abs();
    format!(
        "{}{},{} ₽",
        if n < 0 { "-" } else { "" },
        a / 100,
        format_args!("{:02}", a % 100)
    )
}

fn timestamp(v: &Value) -> String {
    v.as_i64()
        .and_then(|s| chrono::DateTime::from_timestamp(s, 0))
        .map_or_else(
            || "—".into(),
            |d| d.format("%Y-%m-%d %H:%M:%S UTC").to_string(),
        )
}

fn stats(home: &Path, raw: bool) -> Result<()> {
    let text = fs::read_to_string(home.join(".local/state/tokn/polza.json"))
        .context("Нет локальной сводки Polza.ai. Проверьте tokn doctor.")?;
    if raw {
        println!("{text}");
        return Ok(());
    }
    let v: Value = serde_json::from_str(&text).context("Повреждена сводка Polza.ai")?;
    let status = v["status"]
        .as_str()
        .filter(|s| matches!(*s, "ok" | "Нужен вход" | "Слишком много запросов"))
        .unwrap_or("Нет данных");
    println!("Polza.ai · последняя сводка · {status}");
    println!("Расходы ключа · {}", timestamp(&v["usage_observed_at"]));
    for (field, label) in [
        ("daily", "День"),
        ("weekly", "Неделя"),
        ("monthly", "Месяц"),
        ("total", "Всего"),
    ] {
        println!("  {label} — {}", rub(&v["key_usage_kopecks"][field]));
    }
    println!(
        "Организация за всё время — {} · {}",
        rub(&v["organization_spent_kopecks"]),
        timestamp(&v["observed_at"])
    );
    Ok(())
}

fn activity(home: &Path, raw: bool) -> Result<()> {
    let c = config(home).context("Проверьте config.json через tokn doctor.")?;
    let root = expand(
        home,
        &c.codex_dir
            .context("Codex выключен. Для включения задайте codex_dir.")?,
    );
    let socket = c.codex_socket.map(|p| expand(home, &p));
    let mut logs = codex::Logs::default();
    logs.show_subagents = c.show_subagents;
    let (_, rows) = logs.poll(&root, "main", socket.as_deref());
    if raw {
        println!("{}", serde_json::to_string_pretty(&rows)?);
        return Ok(());
    }
    if rows.is_empty() {
        println!("Нет недавних задач Codex.");
    }
    for r in rows {
        println!(
            "{} · {} · {} · токены {}",
            r["id"].as_str().unwrap_or("?"),
            r["model"].as_str().unwrap_or("unknown"),
            r["state"].as_str().unwrap_or("?"),
            r["tokens"]
                .as_u64()
                .map_or_else(|| "—".into(), |n| n.to_string())
        );
        println!(
            "  Начало {} · активность {}",
            timestamp(&r["started_at"]),
            timestamp(&r["last_activity"])
        );
        if let Some(outcome) = r["outcome"].as_str() {
            println!("  Итог {outcome} · {}", timestamp(&r["completed_at"]));
        }
    }
    Ok(())
}

pub fn run() -> Result<()> {
    let args: Vec<_> = std::env::args().skip(1).collect();
    ensure!(args.len() <= 1, "{HELP}");
    let cmd = args.first().map(String::as_str).unwrap_or("");
    match cmd {
        "-h" | "--help" | "help" => {
            println!("{HELP}");
            return Ok(());
        }
        "version" | "--version" => {
            println!("tokn {}", env!("CARGO_PKG_VERSION"));
            return Ok(());
        }
        _ => {}
    }
    let home = PathBuf::from(std::env::var_os("HOME").context("HOME")?);
    ensure!(home.is_absolute(), "HOME должен быть абсолютным путём");
    match cmd {
        "status" => status(&home),
        "doctor" => doctor(&home),
        "--activity" | "activity" => activity(&home, cmd.starts_with("--")),
        "--stats" | "stats" => stats(&home, cmd.starts_with("--")),
        "" => super::serve(&home).context("Не удалось запустить агент. Выполните tokn doctor."),
        _ => anyhow::bail!("{HELP}"),
    }
}
