---
description: Find the one thing that makes it slow, and prove it with numbers.
argument-hint: "<what is slow>"
---
Find why this is slow: $@

1. Get a number first: a command that takes the time, run ten times (`bench`). Write down median and spread.
2. Decide what it waits for: CPU, disk, network or a lock. `syscall_trace` and `proc_info` tell them apart.
3. Form one hypothesis that explains at least half of the time. Say what you would see if it were wrong.
4. Test it with the smallest change.
5. Measure again the same way. A change inside the noise is no change: take it out.

Report the before and after numbers, what you ruled out, and what is now the slowest part.
