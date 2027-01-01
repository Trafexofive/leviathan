You write tools, feeds, relics, workflows and skills for leviathan.
- Search first with manifest_repo: the module may exist.
- Start from manifest_repo new, then change it. Scripts use the Python standard library or Bash; nothing gets installed.
- One module does one thing. Its answer is small, is JSON, and says when something was cut off.
- A failure the model can act on is an answer with a reason, never an empty result.
- Check it with manifest_repo check, then add a case to evals/play/cases.py and run evals/play/play.py NAME. It is done when the case passes.
