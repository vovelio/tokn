use super::*;
use notify::{Event, EventKind, RecommendedWatcher, RecursiveMode, Watcher};
use std::collections::BTreeSet;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{sync_channel, Receiver};

const RECONCILE: Duration = Duration::from_secs(60);
const FALLBACK: Duration = Duration::from_secs(5);
const DEBOUNCE: Duration = Duration::from_millis(200);
const CAPACITY: usize = 256;

struct Changes {
    _watch: RecommendedWatcher,
    events: Receiver<notify::Result<Event>>,
    overflow: Arc<AtomicBool>,
}

enum Update {
    Timer,
    Files(BTreeSet<PathBuf>),
    Scan,
    Restart,
}

impl Changes {
    fn new(root: &Path) -> Result<Self> {
        let meta = fs::symlink_metadata(root)?;
        ensure!(meta.is_file() || meta.is_dir());
        let target = root.to_path_buf();
        let (tx, events) = sync_channel(CAPACITY);
        let overflow = Arc::new(AtomicBool::new(false));
        let lost = overflow.clone();
        let mut watch = RecommendedWatcher::new(
            move |event: notify::Result<Event>| {
                if matches!(&event, Ok(e) if matches!(e.kind, EventKind::Access(_)) && !e.need_rescan())
                {
                    return;
                }
                if matches!(&event, Ok(e) if !e.need_rescan() && !e.paths.is_empty() && !e.paths.iter().any(|p| p.starts_with(&target)))
                {
                    return;
                }
                if tx.try_send(event).is_err() {
                    lost.store(true, Ordering::Release);
                }
            },
            notify::Config::default().with_follow_symlinks(false),
        )?;
        if meta.is_file() {
            // Watch the containing directory so atomic replacement survives.
            watch.watch(
                root.parent().context("parent")?,
                RecursiveMode::NonRecursive,
            )?;
        } else {
            watch.watch(root, RecursiveMode::Recursive)?;
        }
        Ok(Self {
            _watch: watch,
            events,
            overflow,
        })
    }

    fn wait(&self, root: &Path, wait: Duration) -> Update {
        let first = match self.events.recv_timeout(wait) {
            Ok(event) => event,
            Err(std::sync::mpsc::RecvTimeoutError::Timeout) => return Update::Timer,
            Err(_) => return Update::Restart,
        };
        // One fixed interval, never postponed by a continuous stream of writes.
        thread::sleep(DEBOUNCE);
        let mut files = BTreeSet::new();
        let mut scan = false;
        for result in std::iter::once(first).chain(self.events.try_iter().take(CAPACITY)) {
            let Ok(event) = result else {
                return Update::Restart;
            };
            if event.need_rescan() || event.paths.is_empty() {
                return Update::Restart;
            }
            for path in event.paths {
                if !path.starts_with(root) {
                    continue;
                }
                if path == root && matches!(event.kind, EventKind::Remove(_)) {
                    return Update::Restart;
                }
                if path == root || path.extension().is_some_and(|s| s == "jsonl") {
                    files.insert(path);
                } else if matches!(
                    event.kind,
                    EventKind::Create(_)
                        | EventKind::Remove(_)
                        | EventKind::Modify(notify::event::ModifyKind::Name(_))
                ) {
                    scan = true;
                }
            }
        }
        if self.overflow.swap(false, Ordering::AcqRel) {
            Update::Restart
        } else if scan {
            Update::Scan
        } else {
            Update::Files(files)
        }
    }
}

impl Logs {
    // FSEvents can coalesce appends to a long-lived open file.
    #[cfg(any(target_os = "macos", test))]
    fn recent_paths(&self, at: f64) -> BTreeSet<PathBuf> {
        self.files
            .iter()
            .filter(|(_, log)| at - log.last <= 300.0)
            .map(|(p, _)| p.clone())
            .collect()
    }

    fn refresh(&mut self, root: &Path, account: &str, at: f64, update: Update) {
        match update {
            Update::Files(paths) => {
                for path in paths {
                    // Discover new paths through WalkDir so symlink exclusions also
                    // apply to events received while directories are being renamed.
                    let Some(log) = self.files.get_mut(&path) else {
                        self.scan(root, account, at);
                        return;
                    };
                    if log.read(&path, account, at).is_err() {
                        self.files.remove(&path);
                    }
                }
            }
            Update::Scan | Update::Restart => self.scan(root, account, at),
            Update::Timer => {}
        }
    }
}

pub fn monitor(
    root: PathBuf,
    account: String,
    socket: Option<PathBuf>,
    show_subagents: bool,
    out: Shared,
) {
    let root = std::path::absolute(&root).unwrap_or(root);
    // Match canonical watcher paths (e.g. /private/var on macOS) while
    // preserving the final component for symlink rejection and rotation.
    let root = match (root.parent(), root.file_name()) {
        (Some(parent), Some(name)) => parent.canonicalize().map(|p| p.join(name)).unwrap_or(root),
        _ => root,
    };
    let mut logs = Logs {
        show_subagents,
        ..Default::default()
    };
    let mut watch = None;
    let mut update = Update::Scan;
    let mut reconcile = Instant::now();
    #[cfg(target_os = "macos")]
    let mut probe = Instant::now();
    loop {
        if matches!(update, Update::Restart) || (watch.is_none() && Instant::now() >= reconcile) {
            watch = Changes::new(&root).ok();
        }
        if Instant::now() >= reconcile || matches!(update, Update::Restart) {
            update = Update::Scan;
            reconcile = Instant::now() + if watch.is_some() { RECONCILE } else { FALLBACK };
        }
        #[cfg(target_os = "macos")]
        if Instant::now() >= probe {
            probe = Instant::now() + Duration::from_secs(1);
            match &mut update {
                Update::Timer => update = Update::Files(logs.recent_paths(wall_time())),
                Update::Files(paths) => paths.extend(logs.recent_paths(wall_time())),
                _ => {}
            }
        }
        logs.refresh(&root, &account, wall_time(), update);
        let at = wall_time();
        let (quotas, rows) = logs.snapshot(socket.as_deref(), at);
        let mut due = reconcile;
        #[cfg(target_os = "macos")]
        {
            due = due.min(probe);
        }
        if let Some(next) = logs.runtime_due {
            due = due.min(next);
        }
        for row in &rows {
            let expiry = row["last_activity"].as_u64().unwrap_or_default() as f64 + 300.0;
            if expiry >= at {
                due = due.min(Instant::now() + Duration::from_secs_f64(expiry - at + 0.001));
            }
        }
        {
            let mut data = out.lock().unwrap();
            data.quotas = quotas;
            data.cx = rows.iter().take(6).map(wire).collect();
        }
        let delay = due.saturating_duration_since(Instant::now());
        update = if let Some(changes) = &watch {
            changes.wait(&root, delay)
        } else {
            thread::sleep(delay);
            Update::Timer
        };
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn record(name: &str, t: f64) -> String {
        format!(
            "{}\n{}\n",
            json!({"timestamp":t,"type":"session_meta","payload":{"id":"duplicate"}}),
            json!({"timestamp":t,"type":"event_msg","payload":{"type":name}})
        )
    }

    #[test]
    fn equal_stamps_and_fractional_expiration_match_python() -> Result<()> {
        let d = tempfile::tempdir()?;
        fs::write(d.path().join("b.jsonl"), record("task_complete", 100.9))?;
        fs::write(d.path().join("a.jsonl"), record("task_started", 100.9))?;
        let mut logs = Logs::default();
        logs.scan(d.path(), "main", 101.);
        assert_eq!(logs.snapshot(None, 400.).1[0]["state"], "running");
        assert!(logs.snapshot(None, 400.01).1.is_empty());
        Ok(())
    }

    #[test]
    fn bounded_oversize_and_incremental_refresh() -> Result<()> {
        let d = tempfile::tempdir()?;
        let p = d.path().join("log.jsonl");
        let other = d.path().join("other.jsonl");
        fs::write(&p, vec![b'x'; 3 * 1024 * 1024])?;
        let mut logs = Logs::default();
        logs.scan(d.path(), "main", 101.);
        assert_eq!(logs.files[&p].offset, 3 * 1024 * 1024);
        assert!(logs.files[&p].skipping);
        fs::write(&other, record("task_started", 101.))?;
        let mut f = fs::OpenOptions::new().append(true).open(&p)?;
        writeln!(f, "\n{}", record("task_complete", 100.))?;
        let update = || Update::Files(BTreeSet::from([p.clone()]));
        logs.refresh(d.path(), "main", 101., update());
        assert_eq!(logs.files.len(), 1);
        assert_eq!(logs.snapshot(None, 101.).1[0]["state"], "idle");
        fs::remove_file(&p)?;
        logs.refresh(d.path(), "main", 101., update());
        assert!(logs.files.is_empty());
        logs.refresh(d.path(), "main", 101., Update::Restart);
        assert_eq!(logs.snapshot(None, 101.).1[0]["state"], "running");
        Ok(())
    }

    #[test]
    fn recent_probe_reads_appends_without_events() -> Result<()> {
        let d = tempfile::tempdir()?;
        let path = d.path().join("log.jsonl");
        fs::write(&path, record("task_started", 100.))?;
        let mut logs = Logs::default();
        logs.scan(d.path(), "main", 101.);
        assert!(logs.recent_paths(401.).is_empty());
        write!(
            fs::OpenOptions::new().append(true).open(path)?,
            "{}",
            record("task_complete", 102.)
        )?;
        logs.refresh(
            d.path(),
            "main",
            103.,
            Update::Files(logs.recent_paths(103.)),
        );
        assert_eq!(logs.snapshot(None, 103.).1[0]["state"], "idle");
        Ok(())
    }

    #[test]
    fn watch_missing_root_falls_back() {
        let d = tempfile::tempdir().unwrap();
        assert!(Changes::new(&d.path().join("missing")).is_err());
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn inotify_detects_new_file_and_append() -> Result<()> {
        let d = tempfile::tempdir()?;
        let changes = Changes::new(d.path())?;
        let path = d.path().join("example.jsonl");
        let mut f = fs::File::create(path)?;
        for event in ["task_started", "task_complete"] {
            write!(f, "{}", record(event, 100.))?;
            assert!(
                matches!(changes.wait(d.path(),Duration::from_secs(3)),Update::Files(paths) if !paths.is_empty())
            );
        }
        Ok(())
    }
}
