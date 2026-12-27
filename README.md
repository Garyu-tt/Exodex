# Exodex

**Universal Autonomous Agent Environment**

Exodex is an experimental, distributed and modular workspace for people and autonomous agents to collaborate, develop software, and sustain long-running work across sessions and model providers.

**Project and architectural direction:** Mirbi (Garyu-tt).  
**Status:** foundation / interface-first design. No functional release, provider integration, or autonomous runtime is claimed yet.

## Design principles

- Core + plugins; provider-independent identity and capabilities.
- Native C++20 desktop interface using the actual ExoUI library, not a second UI engine.
- Exactly five root sections: **Home · Agents · Projects · Automations · Settings**.
- Persistent conversation DAG with branches, checkpoints, merges, and source-preserving memory.
- Independent participants, asynchronous bounded execution, and explicit permissions.
- Authorized provider authentication only, with capabilities discovered rather than assumed.
- Verifiable results, low overhead, recoverability, and clear distinction between simulated and real integrations.

## Start here

- [Architecture and product requirements](docs/architecture.md)
- [Issue tracker](https://github.com/Garyu-tt/Exodex/issues)

The first milestone is an interactive native interface and its information architecture, before building a large backend. Use separate branches and coordinate work through issues. Keep the original conversation history intact; never merge source code merely because conversation branches are merged.

ExoUI is a separately maintained dependency with restricted access at this stage. Do not publish its private source, credentials, or private build artifacts here. Use an authorized, exact revision when integrating it.

Research rooms must be isolated, bounded, observable, and stopped by the operator. They are experiments, not a claim of consciousness or proof of emergent intelligence.

## Contributions

Reserve a scoped issue before editing. Record the exact source revision, test commands, actual results and limitations. Preserve existing branches and worktrees. Do not introduce unapproved privileged operations, private API access, or account-limit workarounds. The initial project is documentation and design only; license selection and release readiness remain separate maintainer decisions.
