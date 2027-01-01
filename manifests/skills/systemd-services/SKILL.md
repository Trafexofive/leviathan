---
name: systemd-services
description: Running something as a systemd service or timer.
---
- Type=exec for a plain program, notify if it says when it is ready, oneshot for a job. Not forking.
- ExecStart takes an absolute path and no shell. Need a pipe? `bash -c '...'`.
- Restart=on-failure with RestartSec=2. Without it a crash at boot stays down.
- State goes in StateDirectory=, settings in EnvironmentFile=, secrets in LoadCredential=.
- Harden: DynamicUser=yes or User=, NoNewPrivileges=yes, ProtectSystem=strict, ProtectHome=yes, PrivateTmp=yes. Then `systemd-analyze security UNIT`.
- After= orders, Wants= pulls in. You usually need both. The network: network-online.target.
- A timer beats cron: OnCalendar=, Persistent=true, RandomizedDelaySec=.
- After an edit: daemon-reload, restart, then read `journalctl -u UNIT -b`. `systemctl status` alone hides the cause.
