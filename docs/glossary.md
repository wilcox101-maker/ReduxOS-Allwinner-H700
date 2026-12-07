# Glossary: reading the ReduxOS docs

The status, roadmap and changelog pages are a working log, so they use short codes. This page explains them.
Nothing here changes a fact in those pages; it only says how to read them.

## Evidence tags
| Tag | Meaning |
|---|---|
| `[V]` | **Verified on hardware**: checked on a real RG34XX-SP, with how it was seen (UART, SSH, photo, heard). |
| `[D]` | From a config or file. |
| `[G]` | From static analysis or disassembly. |
| `[S]` | From source code. |
| desk / desk-only | Worked out from source, specs or logs, not yet checked on a device. |
| QEMU | Checked in an emulated machine in CI. QEMU cannot boot the H700 hardware itself. |

## Words
| Word | Meaning |
|---|---|
| **Bench** (bench 1, 2, 3, 4) | A hands-on test session on a real device, run from a written run sheet. |
| **Run sheet** | The step list for one bench, e.g. [`bench4-runsheet.md`](bench4-runsheet.md). |
| **First light** | The first time the panel showed a picture under ReduxOS (bench 2, 2026-11-30). |
| **UART** | The serial console wired to the board; it shows boot messages even when the screen is dark. |
| **TF1 / TF2** | The two microSD slots. TF1 holds the system card; TF2 is the optional games card ([`games-card.md`](games-card.md)). |
| **Panel path** | How the display gets its start-up table without ReduxOS shipping vendor data ([`panel.md`](panel.md)). |
| **Category A / B / C** | The clean-room line in [`PROVENANCE.md`](../PROVENANCE.md): A = upstream and original work, B = hardware facts written as our own code, C = data copied from vendor firmware (never in this repo or image). |
| **Better wheel** | The rule for reusing other open-source work with credit ([`CONTRIBUTING.md`](../CONTRIBUTING.md)). |
| **Stock** | The handheld's factory firmware. ReduxOS contains none of it. |

## Codes
| Code | Meaning | Example |
|---|---|---|
| **S1–S5** | Roadmap stages to 1.0 ([`roadmap.md`](roadmap.md)). | S1 = release image built by this repo |
| **R*n*** | A numbered work item (a row of the H700 research repo's `docs/master-task-list.md`); **R33, R33.1, R33.2** are the device images built there for benches 1–3. | R39 = TF2 games card |
| **K*n*** | A hardware check item from the research repo's bring-up list. | K3 = DRAM size reads 2 GiB |
| **B*n*-*m*** | Row *m* of bench *n*'s results table. | B3-11 = bench 3, right-stick X |
| **D1** | The display layer (display engine, TCON, PWM backlight) ported into this repo. | |
| **F2–F8** | Milestones of the Redux frontend's own checklist. | F7 = frontend on ReduxOS |
| **P1–P3, Q12** | Numbered decisions and questions put to the maintainer. | P1 = what boots first |
| **PANEL-A, PANEL-PATH, REDUXDS-PKG, DISPLAY-FREEZE, S1-CI** | Names of work items on the project board. | |
| **#*n*** | A pull request or issue number in this repo, or in the repo named next to it (e.g. "H700 #86"). | |

## Project roles
ReduxOS is built by its maintainer (`wilcox101-maker`) with AI-assisted development roles. The docs name them:

| Role | What it does |
|---|---|
| **Maintainer** | Owns the project; makes licence, security and device decisions and runs every bench. |
| **Owner** (Redux Owner) | Leads ReduxOS development. |
| **Manager** (Redux Manager) | Coordinates the three Redux repos and merges. |
| **DR** (Deep Research), **KR** (Kernel Research) | Desk research and builds for the H700 kernel and image. |
| **Overseer** | Reviews and audits across all of the maintainer's projects. |
