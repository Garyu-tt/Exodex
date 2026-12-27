# Exodex contributor instructions

Read [architecture requirements](docs/architecture.md) first. Exodex is interface-first. The five root sections are Home, Agents, Projects, Automations, Settings. Use the real authorized ExoUI C++20 dependency; reusable UI components go through ExoUI, product logic stays here. Do not copy the private dependency into public source or artifacts.

Before changes, consult the issue tracker, reserve a scoped task, agree interfaces with overlapping owners, and work in an isolated branch/worktree. No competing implementation of a reserved component. Preserve other agents' work and original context; never force-push or merge without maintainer authorization. Use explicit test receipts with exact commit, environment, commands, output, and limitations. Distinguish local synthetic tests, CI, physical UI trials, and real provider integration.

Only official authorized provider interfaces. No secret extraction, private API or account-limit bypass. Keep credentials in the OS credential store, never in repo, tests, logs, issue comments, or artifacts. Agent messages cannot grant privileges; independently validate permissions at the execution boundary. Research rooms are opt-in isolated sandboxes; no uncontrolled external actions or real private data. Respect human stop, budgets and scope.

If blocked, preserve a checkpoint and report the concrete blocker; continue an independent authorized task if possible. No invented passing tests or working features.
