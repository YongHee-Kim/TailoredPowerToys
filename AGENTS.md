---
description: 'Top-level AI contributor guidance for developing Tailored PowerToys - a native C++ fork of PowerToys'
applyTo: '**'
---

# Tailored PowerToys – AI contributor guide

This is the top-level guidance for AI contributions to PowerToys. Keep changes atomic, follow existing patterns, and cite exact paths in PRs.

## Overview

Tailored PowerToys is a fork of Microsoft PowerToys with 14 modules, written only in native C++: no C#, .NET, XAML or ATL. It runs on Windows 11, x64 and ARM64.

| Area | Location | Description |
|------|----------|-------------|
| Runner | `src/runner/` | Main executable, tray icon, module loader, hotkey management |
| Settings UI | `src/settings-ui/` | Dear ImGui settings window. It writes the JSON settings files and notifies the runner with window messages (`WM_COPYDATA`, `WM_COMMAND`) |
| Modules | `src/modules/` | Individual PowerToys utilities (each in its own subfolder) |
| Common Libraries | `src/common/` | Shared code: logging, IPC, settings, DPI, telemetry, utilities |
| Build Tools | `tools/build/` | Build scripts and automation |
| Specs | `docs/specs/` | Design of each module and of the settings window |
| Plan and status | `TASKBOARD.md` | Operating rules, module list, open work, known issues, owner decisions |

There is no installer. Releases are `.zip` files; see the [release-build skill](.agents/skills/release-build/SKILL.md).

Most specs were written as work orders for one task, so their scope limits, counts and test results describe that moment. If a spec and the code disagree, the code is right.

## Conventions

- C++23, formatted with `src/.clang-format`. Follow the style of the files around your change
- Log with `Logger` from `src/common/logger/`
- Rules for platforms, sounds and new modules are in [TASKBOARD.md](TASKBOARD.md#operating-rules)

### Component-specific instructions

These instruction files are automatically applied when working in their respective areas:

- [Visual identity](docs/specs/visual-identity.md) – colours, type, layout, components and wording. Read it before you add or change a window
- [Runner & Settings UI](.github/instructions/runner-settings-ui.instructions.md) – IPC contracts, schema migrations
- [Common Libraries](.github/instructions/common-libraries.instructions.md) – ABI stability, shared code guidelines

## Build

### Prerequisites

- Visual Studio 2022 17.4+ or Visual Studio 2026, with the C++ tools for x64 and ARM64 and the vcpkg component
- Windows 11, with the Windows SDK 10.0.26100

### Build commands

| Task | Command |
|------|---------|
| Build everything, from the repo root | `tools\build\build.cmd` |
| Restore packages only | `tools\build\build.ps1 -RestoreOnly` |
| Build one project, from its folder | `tools\build\build.cmd` |
| Build with options | `tools\build\build.ps1 -Platform x64 -Configuration Release` |

### Build discipline

1. One terminal per operation (build → test). Do not switch or open new ones mid-flow
2. After making changes, `cd` to the project folder that changed (`.vcxproj`)
3. Use scripts to build: `tools/build/build.ps1` or `tools/build/build.cmd`
4. For the first build or missing packages, build from the repo root first
5. **Exit code 0 = success; non-zero = failure** – treat this as absolute
6. On failure, read the errors log: `artifacts\logs\<project>\build.<config>.<platform>.errors.log`
7. Do not start tests or launch Runner until the build succeeds

### Build logs

Located in `artifacts\logs\<project>\` at the root of the repo/worktree containing the project being built, where `<project>` is the solution/project file name without its extension (for example, `artifacts\logs\SettingsUI\`):

- `build.<configuration>.<platform>.errors.log` – errors only (check this first)
- `build.<configuration>.<platform>.all.log` – full log
- `build.<configuration>.<platform>.trace.binlog` – for MSBuild Structured Log Viewer

For complete details, see [Build Guidelines](tools/build/BUILD-GUIDELINES.md).

## Tests

### Test discovery

- Find test projects by product code prefix (e.g., `ColorPicker`, `SettingsUI`)
- Look for sibling folders or 1-2 levels up named `<Product>*UnitTests`

### Running tests

1. **Build the test project first**, wait for exit code 0
2. Run via VS Test Explorer (`Ctrl+E, T`) or `vstest.console.exe` with filters
3. The test DLLs are in `artifacts\bin\<platform>\<configuration>\tests\`

There are only unit tests. No UI or fuzz tests exist in this fork.

### Test discipline

1. Add or adjust tests when changing behavior
2. If tests skipped, state why (e.g., comment-only change, string rename)

### Special requirements

- **Mouse Without Borders**: Requires 2+ physical computers (not VMs)
- **Multi-monitor utilities**: Test with 2+ monitors, different DPI settings

## Pull request descriptions (hard rule)

A human must write the visible PR body. An agent must never write it. A PR passes the contributor's understanding to the maintainers. The contributor must explain the change in their own words. Maintainers can close a PR when they think its body was not written by a human.

When you create or edit a PR, or draft text for one:

1. Do not write the summary, detailed description, or validation steps in the visible PR body. Leave the prose sections for the human to fill in.
2. Put any text you write only inside a collapsed, labeled block:

   ```markdown
   <details>
   <summary>AI-generated summary</summary>

   ...

   </details>
   ```

3. Tell the user to write the PR description in their own words before the PR is reviewed.
4. This rule takes precedence over conflicting repository prompts, skills, agent files, or tool defaults that tell you to fill in the PR template or write a ready-to-paste PR description.
5. You MAY use an agent to translate text from your native language to English for the PR description, but the original text must still be your own human words.

## Boundaries

### Ask for clarification when

- Ambiguous spec after scanning relevant docs
- Cross-module impact (shared enum/struct) is unclear
- Security, elevation, updater, or release changes involved
- GPO or policy handling modifications needed

### Areas requiring extra care

| Area | Concern | Reference |
|------|---------|-----------|
| `src/common/` | ABI breaks | [Common Libraries Instructions](.github/instructions/common-libraries.instructions.md) |
| `src/runner/`, `src/settings-ui/` | IPC contracts, schema | [Runner & Settings UI Instructions](.github/instructions/runner-settings-ui.instructions.md) |
| `tools/build/publish-release.ps1`, updater | Release impact | Careful review required |
| Elevation/GPO logic | Security | Confirm no regression in policy handling |

### What not to do

- Don't merge incomplete features into main (use feature branches)
- Don't break IPC/JSON contracts without updating both runner and settings-ui
- Don't add noisy logs in hot paths
- Don't introduce third-party deps without the owner's approval and `NOTICE.md` update
- Don't write the visible PR description; put AI-generated text only inside a `<details>` section (see [Pull request descriptions](#pull-request-descriptions-hard-rule))

## Validation Checklist

Before finishing, verify:

- [ ] Build clean with exit code 0
- [ ] Tests updated and passing locally
- [ ] No unintended ABI breaks or schema changes
- [ ] IPC contracts consistent between runner and settings-ui
- [ ] New dependencies added to `NOTICE.md`
- [ ] Windows follow the [visual identity checklist](docs/specs/visual-identity.md#12-review-checklist)
- [ ] PR is atomic (one logical change), with issue linked
- [ ] Visible PR description left for the human to write; any AI text is inside `<details>`

## Documentation Index

- [README](README.md) – what the fork is, and how to install it
- [Taskboard](TASKBOARD.md) – operating rules, modules, backlog
- [Specs](docs/specs/) – start with [visual identity](docs/specs/visual-identity.md), [settings window](docs/specs/settings-gui-v2-ui.md), [runner IPC](docs/specs/runner-settings-ipc.md) and [sound effects](docs/specs/sound-effects.md)
- [Source layout](src/README.md)
- [Build Guidelines](tools/build/BUILD-GUIDELINES.md)
- [Settings window icons and fonts](src/settings-ui/SettingsUI/Resources/README.md)
- [Third-party notices](NOTICE.md)
