# DeepSearch — Leviathan manifest module

Five-stage evidence-backed research pipeline running on the Leviathan runtime
(opencode-go free lanes). Top-level agent: **deepsearch**.

## Layout

    agent.yml                 orchestrator (imports all stages + diagram tools)
    system.md / persona.md    orchestrator operating contract
    agents/scout/             stage 1: decompose + search + rank        (iceman-contributor-free)
    agents/fetcher/           stage 2: fetch + atomic claims/quotes    (iceman-contributor-free)
    agents/verifier/          stage 3: cross-check verdicts            (subq-savant-1.4-free)
    agents/synthesizer/       stage 4: final cited answer              (subq-savant-1.4-free)
    agents/critic/            stage 5: adversarial pass (optional)     (iceman-contributor-free)
    tools/web_search/         Brave API primary, DDG fallback (bash tool)
    tools/web_fetch/          bounded URL fetch + text extraction (bash tool)
    skills/evidence-first/    atomic claims, verbatim quotes, URLs
    skills/claim-verification/ verdicts + derivative-source detection
    workflows/deep-research.yml  executable spine mirroring the stages

Model diversity is deliberate: verifier/synthesizer run a different free
model than scout/fetcher/critic, so confirmation is never the same mind
re-reading itself. Paid deepseek-v4.1-flash is fallback only
(weekly Go quota was exhausted at creation). subq-savant-1.4-free was
live-tested and rejected (refuses tool calls).

## Diagram slot

The orchestrator imports diagram-junky tools
(playground/diagram-junky/manifests/tools/diagram-render + diagram-workspace)
for comparative/spatial answers. Attach when useful; never block on it.

## Contract (all stages)

- Atomic claims: claim | source URL | verbatim quote (max 280 chars).
- Artifact handoffs: ds-scout / ds-fetch / ds-verify / ds-answer / ds-critique-<topic>.
- Return at most 10 lines: headline, artifact slug, counts, blockers.
- completion_policy: promote on every stage (free tier thought-close).
- English output unless the question specifies another language.

## Run

    leviathan -m deepsearch "Rust 1.85 vs 1.84 for a library author?"

Internal smoke tests may use ephemeral sessions; operator sessions persist.
