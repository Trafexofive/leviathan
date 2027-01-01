---
description: Threat model of a self-hosted service, ending in config changes.
argument-hint: "<service>"
---
Threat-model this service: $@

Read its config, compose file or unit, and what it listens on, before you reason about it.

1. **What it guards:** data, keys, and what it can reach on the network.
2. **Ways in:** every port, file, queue and admin page, and who can reach each one today.
3. **If it falls:** what an attacker holding this process can do next. Check user, capabilities, mounts and tokens.
4. **Findings:** likely and harmful first. Name the setting, the line it is on and the value it should have.

Skip generic advice. Everything you list has to be visible in what you read.
