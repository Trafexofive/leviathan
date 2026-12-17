# manifests-lab — non-PROD manifest modules

Policy: `manifests/` holds ONLY production-ready modules. Experimental, new,
unpolished, or untested manifests/agents/tools/workflows/prompts live here
(or in package/overlay roots) until promoted.

LEVIATHAN discovers this directory automatically as a secondary manifest root
(sibling of `manifests/`): agents, tools, workflows, prompts, commands, etc.
show in the manifest pages with `origin = manifests-lab · lab`. Promote to
`manifests/` once validated/stable. Extra roots can also be supplied via
`LEVIATHAN_MANIFEST_DIRS` (colon-separated paths) for package/module overlays.
