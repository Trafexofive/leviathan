# Building

C++17, GNU make, and four libraries: curl, jsoncpp, readline, md4c.

```bash
# Arch
sudo pacman -S --needed base-devel curl jsoncpp readline md4c
# Ubuntu 24.04
sudo apt install build-essential libcurl4-openssl-dev libjsoncpp-dev libreadline-dev libmd4c-dev

make -j"$(nproc)" install      # → ~/.local/bin/leviathan
```

Each compile job takes close to 1 GB of memory, so use a smaller `-j` on a machine with little RAM.

## With and without inkcell

The terminal interface comes from [inkcell](INKCELL_INTEGRATION.md), looked up at `../inkcell` or
`INKCELL_ROOT`. When it is not there, the build says so and leaves the interface out. What remains:

| Works | Needs inkcell |
|---|---|
| `leviathan run --ephemeral -p "…"` | `leviathan` on its own, the chat and the hub |
| `leviathan serve` and `leviathan-server` | the UI tests (`test-chat-scene`, `test-ui-view`, …) |
| `list`, `sessions`, `config`, `manifest` | |

Run `make clean` after adding or removing inkcell.

## Tests

`make all-tests` runs the core suites. `make help` lists the rest.

`make play-sessions` opens several sessions at once in the real app, inside tmux, with a slow
scripted model and no key. It checks the screen and the saved files: leaving a running session,
coming back, questions, stopping, quitting and `kill -9`. Run it after every change to the
interface or to sessions. It takes about 15 seconds and needs tmux and Python. `ONLY=word` runs the
walks whose name contains that word.
