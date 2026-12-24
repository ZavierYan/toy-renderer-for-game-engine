## Agent skills

### Issue tracker

Issues and specs are tracked in GitHub Issues (`ZavierYan/toy-renderer-for-game-engine`) via `gh`. See `docs/agents/issue-tracker.md`.

### Triage labels

Uses the five default triage labels (`needs-triage`, `needs-info`, `ready-for-agent`, `ready-for-human`, `wontfix`). See `docs/agents/triage-labels.md`.

### Domain docs

Single-context layout (`GLOSSARY.md` and `docs/adr/` at the repo root). See `docs/agents/domain.md`.

### Build, test, and worktrees

Windows build/test/lint entrypoint: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` (`-Smoke` adds GPU smoke runs). Offline git-worktree CMake configure (reuses main repo `build/_deps/*-src`): `scripts/configure-worktree.ps1`.
