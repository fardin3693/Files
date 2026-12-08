# Files — project instructions

Files is a desktop file manager. The current reference application is a Windows/.NET WinUI 3 app in `src/`. The migration target is **Omarchy Linux**. This is a staged, modular migration—not a one-shot rewrite. Implementation language and GUI/runtime have not been selected.

## Product constraint: preserve UI/UX

Treat the current app as the product specification. Preserve its screens, information architecture, visual hierarchy, controls, interactions, shortcuts, settings, localization, and user-facing features. Do not redesign, simplify, remove, rename, or silently replace features. Core logic, storage, platform integration, and implementation technology may change. Linux-required differences must be explicitly documented, justified, and kept as close to the current experience as practical.

## Start here

- Read [`docs/OMARCHY-MIGRATION.md`](docs/OMARCHY-MIGRATION.md) for the modular plan, parity bar, and current first task.
- The C# app in `src/` remains the behavioral and visual reference. Do not remove, move, or weaken it during migration.
- Do not assume Rust or any other language/toolkit is the target; make that choice only after documenting the baseline and comparing options against UI fidelity and Linux requirements.

## Repository-wide rules

- Follow `.editorconfig`; preserve the line-ending convention of each file and keep diffs focused.
- Inspect the smallest relevant area first. Prefer targeted searches, file ranges, and focused diffs over dumping generated or large files.
- Do not read generated `bin/` or `obj/` output unless directly relevant. Do not edit generated files.
- Keep user-visible strings localized and follow existing resource conventions where applicable.
- File operations, path handling, settings migration, archives, previews, drag-and-drop, shell integration, and permissions are high-risk. Preserve edge cases and test destructive behavior safely.
- Never discard unrelated work. Record why a dependency is needed, its license/source, maintenance, and build impact before adopting it.
- Run focused checks for each module. Report exact commands, results, and any behavior that could not be verified.

## Work style

Work in small, independently reviewable modules. Establish a known-good baseline and acceptance criteria before implementation. Keep the reference app intact. User-facing modules require tests and UI/UX parity evidence; a successful compile alone is not completion. Ask before changing product scope, UI/UX, supported targets, settings/data compatibility, or architecture. Do not present a partial migration as feature-complete.
