# AGENTS.md

> Fit the feature to the design. If it doesn't fit, stop and say so. Don't bolt it on.
>
> For how to apply this in specific situations, see [PLAYBOOK.md](PLAYBOOK.md).

## Principles

1. **Clean**: Code is readable, named well, and has no dead weight.
2. **Modular**: Each unit does one job behind a small, clear interface.
3. **Separated concerns**: Keep domain logic, I/O, UI, and config apart. A change in one should not leak into the others.
4. **Natural fit, not bolt-on**: A request tells you *what* to build. It does not give you permission to break the architecture. Being asked is never a reason to hack.
5. **Stop early, speak up**: If a feature can't be added cleanly, stop before you write the code and recommend the refactor it needs.
6. **Least new code**: Solve the whole problem with the smallest complete change. Deleting code beats adding it.

## Tools

| Tool | Role | Answers |
|------|------|---------|
| **graphify** | Map the code | *Where does this belong? What does it touch?* |
| **ponytail** | Keep the change small | *What is the least code that fully works?* |

Each tool has its own job. graphify decides **where** the change goes. ponytail decides **how small** it is. The fit check decides **whether** to build it at all. ponytail never overrides a failed fit check.

## Workflow

1. **Understand**: Restate the goal. Read the code the change will touch and the code connected to it.
   - **graphify**: If `graphify-out/graph.json` exists, query it before you grep. Use `def`, `callers`, `callees`, `importers`, and `tests` to list everything the change must reach. If there's no graph, a plain search is fine for one lookup. Build a graph if the codebase is large or new to you, or if you expect many questions about it.
2. **Locate**: Decide where the feature belongs in the current architecture.
   - **graphify**: Use `query "<feature>"` to find the community (module) it belongs to. Use `explain <node>` to learn that module's job.
3. **Fit check**: Ask: *Can this be built naturally, using existing boundaries and patterns?*
   - **graphify evidence**: Use `path <A> <B>` to see whether the change would link communities that aren't linked today. Also watch for god nodes (oversized hubs) the change would make bigger. Either one is a fit-check failure.
   - **Yes**: Go to step 4.
   - **No**: **STOP.** Don't write the code. Report:
     - why it doesn't fit (which boundary or concern it would break, with graph evidence),
     - the refactor you recommend (smallest version that makes it clean),
     - the trade-off: refactor first, or accept a hack you name explicitly.
     Wait for the user to decide.
4. **Build**: Make the smallest clean change. Follow existing conventions.
   - **ponytail ladder**: Take the first option that fully works:
     1. Skip what wasn't asked for.
     2. Reuse something already in the codebase.
     3. Use the standard library or a platform feature.
     4. Use a dependency that's already installed.
     5. Write one clear line.
     6. Write the minimum code that works.
   - Finish every caller, test, and fixture the change breaks. Add no abstractions, options, or "for later" code.
   - If the user accepts a named hack, mark it with a comment: `shortcut: <limit>, <when to upgrade>`.
   - Never cut: validation at trust boundaries, error handling that prevents data loss, security, accessibility, or anything the user asked for.
5. **Verify**: Build, test, and lint. Check that no concern leaked across a boundary.
   - **ponytail-review**: Review the diff for correctness, safety, test coverage of risky code, and lines that aren't needed.
   - **graphify**: Run `--update`, then check that no new cross-community edges or cycles appeared.
6. **Report**: Say what changed, where, and any follow-ups.
   - **ponytail**: End with one or two lines on what you skipped or didn't check, and any risk the user must know. To list open shortcuts, run `ponytail-debt`.

## Red flags (trigger the fit check)

- Adding `if (specialCase)` branches to unrelated code
- Copy-pasting logic instead of reusing it (ponytail step 2 should have found it)
- One module reaching into another's internals (a new graphify edge between communities)
- A function or file growing a second responsibility (a god node getting bigger)
- Needing global state, flags, or "temporary" workarounds to make it work
