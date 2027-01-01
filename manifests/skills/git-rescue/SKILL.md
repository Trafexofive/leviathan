---
name: git-rescue
description: Lost commits, a bad rebase or merge, a wrong push. Read before any command that could lose more.
---
- First `git status`, then `git branch rescue` on HEAD. Committed work stays for weeks.
- `git reflog` shows where HEAD was; `git branch back HASH` brings it back.
- Deleted branch, dropped stash, staged but never committed: `git fsck --lost-found`.
- Stuck halfway: `git rebase --abort`, `git merge --abort`. ORIG_HEAD is the place before.
- Undo a commit, keep the work: `git reset --soft HEAD~1`. Others have it: `git revert HASH`, a merge with `-m 1`.
- Conflicts: `git checkout --conflict=diff3 FILE` shows the ancestor. In a rebase, ours is the branch you go onto.
- Wrong branch: cherry-pick to the right one first, then take it off here.
- A pushed secret: revoke it. Rewriting does not unpublish it.
- `reset --hard`, `clean -fd`, `checkout .` and `push --force` lose work. Ask first; prefer `--force-with-lease`.
