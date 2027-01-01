---
description: Blameless postmortem from logs and history, with the one fix that matters most.
argument-hint: "<incident>"
---
Write a postmortem of: $@

Work from evidence. Read the journal, the container logs and the commits around the time before you write a word.

1. **What happened:** two sentences, with start and end times and who noticed.
2. **Timeline:** one line per event with its source (log line, commit, unit). Mark what you infer.
3. **Cause:** the chain from trigger to effect. Keep asking why until the answer is something we control.
4. **Why it was not caught:** the missing test, alert or limit.
5. **Fixes:** at most five, each one checkable, the most valuable first. Say which would have prevented it and which only shortens it.

Leave out blame and adjectives. If the evidence does not reach the cause, say where it ends.
