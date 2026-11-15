# bigscreen

## Agent skills

### Issue tracker

Issues are tracked as local markdown files under `.scratch/<feature>/`. See `docs/agents/issue-tracker.md`.

### Domain docs

Single-context: one `GLOSSARY.md` and `docs/adr/` at the repo root. See `docs/agents/domain.md`.

## The check before a merge

Run `tools/check.sh` (or `mise run check`) before merging a branch, with `--windows` when the change can reach the Windows build. It must exit 0. See [docs/development.md](docs/development.md), "Building and testing"; the environment switches are in [docs/environment.md](docs/environment.md).
