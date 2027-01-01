---
name: c-debugging
description: Crashes, leaks and wrong answers in C and C++. Use when a native program misbehaves.
---
- Reproduce first, with the exact input. No fix without a failing case.
- Build it with -fsanitize=address,undefined -g -O1 and run that. Most crashes explain themselves there (c_check does this for one file).
- No sanitizer report: crash_trace for the backtrace, then read the frame that owns the bad value, not the one that used it.
- It hangs or cannot find a file: syscall_trace with show files or errors.
- Works in debug, fails in release: undefined behaviour until proven otherwise. Look for uninitialised reads, aliasing, signed overflow, a missing return.
- Threads: rebuild with -fsanitize=thread, never together with address.
- Fix the cause in one place. Keep the failing case as a test. Run the sanitizer build again before you call it done.
