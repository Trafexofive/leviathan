---
name: compose-projects
description: A project that runs with Docker Compose and a Makefile.
---
- One compose file, one Makefile. `make up`, `down`, `logs`, `ps`, `test`, `clean` and `help` exist and do only that.
- Pin images to a minor version. Publish to 127.0.0.1 unless another machine needs it.
- Every service has a healthcheck, and depends_on waits for service_healthy.
- Data lives in named volumes, config in read-only binds, secrets in files. Nothing secret in the image or in `environment:` that is committed.
- Drop what it does not need: cap_drop ALL, no-new-privileges, read_only with a tmpfs for /tmp, a fixed user.
- `restart: unless-stopped`, and a memory limit on anything that can grow.
- `make up` uses `up -d --wait`, so it fails when the service does.
- `make clean` removes this project and nothing else: a fixed project name, never `prune`.
