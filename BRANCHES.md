# Branches of this fork

This fork ports LibreSprite to **MorphOS** and **AmigaOS 4** (PowerPC, big-endian,
AmigaDOS). Upstream project: https://github.com/LibreSprite/LibreSprite

| Branch     | Role | Who commits |
|------------|------|-------------|
| `master`   | Exact mirror of upstream `LibreSprite/LibreSprite:master`. Kept in sync with GitHub's **Sync fork** button. | Nobody. Never commit here. |
| `morphos`  | **Main branch of the port, shared by MorphOS and AmigaOS 4.** Default branch of the fork. Releases are tagged here. | Port maintainers. Changes from `amigaos4` arrive through pull requests. |
| `amigaos4` | Working branch for the AmigaOS 4 version. | AmigaOS 4 developer(s). |

The port is based on the stable LibreSprite **v1.3** tag, not on upstream `master`.
GitHub showing "N commits ahead, M commits behind LibreSprite:master" is expected:
"ahead" are the port commits, "behind" is upstream development after v1.3.

## One code base for both systems

Most of the port applies to both systems: big-endian fixes (QOI, scripts image data,
`.ase`/FLI header seeks), AmigaDOS paths and the volume list in the file dialog,
Amiga keys acting as Ctrl, redraw fixes. To avoid two ports that drift apart, both
systems build from the same branch (`morphos`), with the differences behind
preprocessor checks:

- Code for **both** systems: AmigaDOS semantics, big-endian. Until a common macro
  exists, use `#if defined(__MORPHOS__) || defined(__amigaos4__)`.
- Code for **one** system: `#ifdef __MORPHOS__` or `#ifdef __amigaos4__`.
- Many existing blocks are `#ifdef __MORPHOS__` only because MorphOS came first. When
  one of them is also right for AmigaOS 4, widen the check in your change and say so
  in the commit message.

Planned: a common macro (for example `AMIGA_DOS`, defined for both systems in
`CMakeLists.txt`) to replace those combined checks.

## Everyday workflow

### Bring the latest port changes into `amigaos4`

```sh
git fetch origin
git switch amigaos4
git merge origin/morphos
git push origin amigaos4
```

Do this regularly (at least before starting a pull request) so `amigaos4` does not fall
behind the shared code.

### Move AmigaOS 4 work into the shared branch

When a change in `amigaos4` is stable and does not break the MorphOS build, open a
pull request on GitHub from `amigaos4` into `morphos`. MorphOS-only maintainers check
that MorphOS still builds and runs before merging.

### Keep `master` in sync with upstream

On GitHub: fork page > branch `master` > **Sync fork** > **Update branch**. Or:

```sh
git fetch upstream
git switch master
git merge --ff-only upstream/master
git push origin master
```

`--ff-only` fails if anybody committed to `master` by mistake: that commit must be
moved to another branch first.

### Send a generic fix upstream

Fixes that are not specific to Amiga systems (they also affect Linux/Windows) can be
proposed to LibreSprite. Create a branch from a clean `master`, apply only that fix,
and open a pull request against `LibreSprite/LibreSprite:master`:

```sh
git fetch upstream
git switch -c fix-something upstream/master
git cherry-pick <commit>        # or apply the change by hand
git push origin fix-something
```

## Releases and tags

Releases are built from `morphos` and tagged with the system and the port version:
`mos-beta-0.1`, `mos-0.2`… (MorphOS), `os4-beta-0.1`… (AmigaOS 4). Keep the
unstripped binary of each release: crash addresses sent by testers can only be
translated with the exact binary of that tag.
