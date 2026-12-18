const samples = [
  {
    "v": 1,
    "boot_id": "0123456789abcdef0123456789abcdef",
    "source": "desktop",
    "seq": 7,
    "sent_at": 1800000000,
    "sessions": [
      {
        "id": "s1",
        "tool": "codex",
        "model": "gpt",
        "state": "running",
        "tokens": 1240
      }
    ],
    "quotas": [
      {
        "provider": "codex",
        "account": "main",
        "window_s": 18000,
        "used_pct": 35,
        "observed_at": 1799999940,
        "reset_at": 1800007200
      },
      {
        "provider": "codex",
        "account": "main",
        "window_s": 604800,
        "used_pct": 21,
        "observed_at": 1799999940,
        "reset_at": 1800086400
      }
    ],
    "balances": [
      {
        "provider": "polza",
        "account": "main",
        "available_kopecks": 85000,
        "observed_at": 1799999940
      }
    ]
  },
  {
    "v": 1,
    "boot_id": "0123456789abcdef0123456789abcdef",
    "source": "laptop",
    "seq": 3,
    "sent_at": 1800000001,
    "sessions": [
      {
        "id": "s1",
        "tool": "opencode",
        "model": "qwen",
        "state": "permission",
        "tokens": null
      }
    ],
    "quotas": [
      {
        "provider": "codex",
        "account": "main",
        "window_s": 18000,
        "used_pct": 38,
        "observed_at": 1800000000,
        "reset_at": 1800007200
      }
    ],
    "balances": [
      {
        "provider": "polza",
        "account": "main",
        "available_kopecks": 84720,
        "observed_at": 1800000000
      }
    ]
  }
];
