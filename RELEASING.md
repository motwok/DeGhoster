# Releasing DeGhoster

DeGhoster is released as a ZIP and an MSI attached to a GitHub release, with
[Semantic Versioning](https://semver.org) (0.x before 1.0), plus `SHA256SUMS` over both.

**Every merge into `master` that changes the product is a release**, that is changes to `src/`,
`packaging/`, `assets/`, the CMake files, `vcpkg.json`, `dotnet-tools.json`, `LICENSE` or `NOTICE`. Merges that only
touch documentation, tests or CI build nothing new; they are listed in the next real release. There is no
manual release step: merging a pull request is the approval.

## Workflows at a glance

| Workflow | File | Trigger | What it does |
|---|---|---|---|
| **Build** | `build.yml` | PR to `master`, push to `master`, started by the auto-merge | Checks, tests and coverage (100 %). On `master`, if the product changed since the last release, it builds the packages with the next version, smoke-tests them and then publishes the release `vX.Y.Z` with the packages. |
| **Release Drafter** | `release-drafter.yml` | PR events, push to `master` | Labels pull requests from their Conventional Commit titles and keeps the release notes of the next version up to date. |
| **Dependabot** | `.github/dependabot.yml` | daily | Opens PRs for the GitHub Actions used and the test packages. |
| **Dependabot auto-merge** | `dependabot-automerge.yml` | daily | Merges the Dependabot PRs whose checks are green and then starts the Build workflow, because a merge made by the workflow token starts no build of its own. |

## Release flow

```mermaid
flowchart LR
  O[maintainer merges a PR] --> M[master]
  D[Dependabot PR, auto-merged when green] --> M
  M --> C{product files<br/>changed since last release?}
  C -- "no (docs, tests, CI)" --> Q[no release,<br/>listed in the next one]
  C -- yes --> B[Build workflow:<br/>tests, coverage 100%,<br/>release programs and packages]
  B --> T{smoke test:<br/>install the MSI,<br/>version, start and quit}
  T -- ok --> R[publish release vX.Y.Z<br/>with ZIP, MSI, SHA256SUMS]
  T -- fails --> N[no release, nothing published,<br/>GitHub notifies the maintainer]
```

1. A change is merged into `master` through a PR (feature branch, squash merge).
2. The Build workflow runs all tests; below 100 % test coverage it fails.
3. It takes the next version from Release Drafter and builds the release programs and both packages with
   that version.
4. The **smoke test** installs the MSI, checks that the program reports the release version, starts and
   quits it, uninstalls it and checks the ZIP. If it fails, there is no release and nothing is published.
5. Only then the release `vX.Y.Z` is published on exactly that commit, with notes generated from the
   merged pull requests and the packages attached. A version never exists without its packages.

Releases are only made from the tip of `master`; a manual run on another branch or an older commit builds
and tests but releases nothing. Pull requests build packages with version `0.0.0`.

## Version numbers

The next version follows from the labels of the merged pull requests:

| Labels | Version step |
|---|---|
| `breaking` | major |
| `feature`, `enhancement` | minor |
| anything else (`fix`, `docs`, `chore`, `dependencies`, no label) | patch |

Labels are set automatically from Conventional Commit titles (`feat:`, `fix:`, `docs:`, ...).
Pull requests from forks are the exception, because their token is read-only: set the label by hand
before merging. Add the
`skip-changelog` label to leave a PR out of the notes.

## Rollback

Releases are never rebuilt. To go back, install the packages of an earlier release.

## Code signing

The packages are not signed. Windows SmartScreen may warn when the MSI is run.
