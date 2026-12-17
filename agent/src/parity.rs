//! Exercise the archived Python reference and the Rust collector on identical rollouts.
use super::*;
use std::process::Command;

#[test]
fn python_rollouts() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let t = now() - 60;
    for (index, terminal) in ["task_complete", "turn_aborted", "turn_complete", ""]
        .iter()
        .enumerate()
    {
        let start = t + index as u64 * 8;
        let mut f = fs::File::create(dir.path().join(format!("{index}.jsonl")))?;
        for (i,(kind, payload)) in [
            ("session_meta",json!({"id":format!("synthetic-{index}"),"cwd":"/private/path"})),
            ("event_msg",json!({"type":"task_started","turn_id":"private-turn"})),
            ("turn_context",json!({"model":"gpt-5.3-codex"})),
            ("event_msg",json!({"type":"token_count","info":{"total_token_usage":{"total_tokens":index}},
              "rate_limits":{"primary":{"used_percent":38.5,"window_minutes":300,"resets_in_seconds":1024},
              "secondary":{"used_percent":21.5,"window_minutes":10080,"resets_at":t+7200}}})),
            ("event_msg",json!({"type":terminal,"error":if index==2 {json!({"message":"private"})} else {Value::Null}}))
        ].into_iter().enumerate(){
            writeln!(f,"{}",json!({"type":kind,"payload":payload,"timestamp":start+i as u64}))?;
        }
        write!(f, "{{\"broken\":")?;
    }
    let python = Command::new("python3")
        .current_dir(Path::new(env!("CARGO_MANIFEST_DIR")).parent().unwrap())
        .env_clear()
        .env("PATH", std::env::var_os("PATH").unwrap_or_default())
        .env("HOME", dir.path())
        .args([
            "-B",
            "-S",
            "-c",
            r#"
import json,sys,time
from agent.providers.codex import Codex
c = Codex(sys.argv[1])
print(json.dumps([c.poll(), c.activity(time.time())]))
"#,
        ])
        .arg(dir.path())
        .output()?;
    assert!(
        python.status.success(),
        "{}",
        String::from_utf8_lossy(&python.stderr)
    );
    let expected: Value = serde_json::from_slice(&python.stdout)?;
    let actual = serde_json::to_value(codex::Logs::default().poll(dir.path(), "main", None))?;
    assert_eq!(actual, expected);
    assert!(!actual.to_string().contains("private"));
    Ok(())
}
