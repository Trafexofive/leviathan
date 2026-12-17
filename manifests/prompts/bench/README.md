# Bench prompts

Adversarial maintainer/benchmark prompts for red-teaming LEVIATHAN on real work.
Run one as the turn prompt (optionally with a named session) and hold the agent
to evidence, PTY testing, and the deliverables contract.

- `maintainer-redteam.md` — take one existing inkcell product, baseline it,
  stress every feature in a real PTY, break config/persistence edge cases, audit
  the code, fix proven defects, and report harness friction with exact manifest
  diffs.
- `cmus-reinvent.md` — clone cmus as a clean-room reference, reverse-engineer
  its feature/UX contract, and reinvent a real music-player TUI on INKCELL
  (C++17) with playback/persistence/PTY stress and the same evidence bar.
