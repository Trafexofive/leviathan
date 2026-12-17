# Manifest Modules — Package Management

Manifest modules are packages: an agent, tool, feed, relic, workflow, command,
skill, prompt, or context module is a manifest file plus optional sibling
assets/scripts. LEVIATHAN resolves multiple manifests roots (first hit per
kind+name wins; all roots are listed in manifest pages with `origin`):

1. explicit `--manifest-dir` / override path
2. `LEVIATHAN_HOME/manifests` and sibling `LEVIATHAN_HOME/manifests-lab`
3. `~/.config/leviathan/manifests`, `~/.local/share/leviathan/manifests`
4. extra roots: `LEVIATHAN_MANIFEST_DIRS` (colon-separated) / config `manifest_dirs`
   / Settings MODEL → Extra Manifest Dirs
5. project roots: `./manifests` + `./manifests-lab` walking up to the nearest
   `.git` boundary (no bleed from enclosing workspaces)
6. binary-adjacent / share install dirs (`.../share/leviathan/manifests{,-lab}`)

PROD-only policy: `manifests/` holds production-ready modules only. Anything
experimental/unpolished/untested lives in `manifests-lab/` (auto-discovered,
source/origin labeled `lab`) or another overlay root until promoted.

## CLI: `leviathan manifest`

```bash
leviathan manifest list
leviathan manifest validate <path|name|kind:name>
leviathan manifest import <module-dir|file> [--to <manifests-root>] [--force]
leviathan manifest export <name|path|kind:name> <dest-dir-or-file>
leviathan manifest fork <name> <workspace-path>      # same copy semantics as export
leviathan manifest disable <name|path>               # rename manifest file -> *.disabled
leviathan manifest enable <name|path>
leviathan manifest archive <name|path>               # move module to <root>/.trash/ (never hard-delete)
```

- `import`: copies module into `<root>/<kind-subdir>/<name>` (or preserves file
  layout for loose workflow/command YAML), writes `package.yml` provenance
  (`name`, `kind`, `imported_from`); collision refuses unless `--force`.
- `export`/`fork`: copies a registry module out to a workspace/local path
  without rewriting relative imports (specialize in place).
- `disable`/`enable`: non-destructive filename suffix toggle (discovery skips
  files whose names contain `.disabled`? — currently file suffix is not auto-
  loaded by the agent loader; rename back with `enable`).
- `archive`: moves module dir/file into `<root>/.trash/` with collision suffix;
  never hard-deletes.
- Validation is schema/reference-light (kind detection + required core fields);
  warnings do not block.

## Programmatic / Hub status

Manifest discovery + source/origin labels + multi-root precedence are wired in
`src/manifest/agent_catalog.hpp`; Settings → MODEL has Extra Manifest Dirs.
Prompt/skill/command modules under `commands/`, `prompts/`, `skills/` are
discovered dynamically (`discoverDynamicChatCommands`). Hub manifest-page CRUD
UI (create from template / inline validate / import-export dialogs) remains a
follow-up on top of the CLI/package primitives above.
