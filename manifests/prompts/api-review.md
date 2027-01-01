---
description: Review a header or public interface for how it will be misused.
argument-hint: "<header or module>"
---
Review the interface of: $@

Read the header, then three real callers. Judge the interface, not the implementation.

- **Misuse:** which call compiles and is wrong? Two bools in a row, a pointer that may be null, an order that matters.
- **Ownership:** who frees it, how long a returned reference lives, what threads may call it.
- **Errors:** can the caller tell what went wrong, and can they ignore it by accident?
- **Cost:** hidden allocations, copies and locks. What does including this header rebuild (`include_graph`)?
- **Size:** what can be private or go away.

Give at most seven findings, worst first. Each one: the line, the wrong call it allows, the signature that prevents it.
