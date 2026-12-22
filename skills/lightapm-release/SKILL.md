---
name: lightapm-release
description: 'Prepare and publish a LightAPM release - bump version, build, test, package, update backup, tag, push and publish the GitHub release. Use when the user asks to release, tag or publish LightAPM.'
---

# LightAPM Release

## Steps

1. **Bump version** in `src\app_version.h` only:
   - `LIGHTAPM_VERSION_MAJOR/MINOR/PATCH`
   - `LIGHTAPM_VERSION_ANSI` (e.g. `"1.0.0"`)
   - `LIGHTAPM_VERSION_WIDE` (e.g. `L"1.0.0"`)
   The window title and `resources\LightAPM.rc` VERSIONINFO both consume this header.
2. **Build, test and package locally**:
   ```powershell
   .\scripts\release-local.ps1 -BackupDir <backup-directory>
   ```
   This runs `scripts\build.bat` (compiles `LightAPM.exe` and `LightAPM-tests.exe` and runs the tests), creates `dist\LightAPM-v<version>-win64.zip` and `.sha256` (or in the backup directory when `-BackupDir` is given) and syncs the backup copy. The zip contains `LightAPM.exe`, `README.md`, `LICENSE`, `scripts\`, `resources\`, `docs\screenshots\` and `src\`.
3. **Verify**:
   - `scripts\build.bat` ended with `TEST_OK` and `BUILD_OK`.
   - Zip and `.sha256` match (`Get-FileHash`).
   - `git status` only contains intended release changes; no build artifacts, personal paths or test data.
4. **Commit, tag and publish** (only when explicitly requested):
   ```powershell
   git add -A
   git commit -m "chore(release): v<version>"   # Conventional Commits, English, imperative, lowercase
   git tag v<version>
   git push origin main
   git push origin v<version>
   ```
   Pushing the `v<version>` tag runs `.github\workflows\release.yml`: it rebuilds with MSYS2 UCRT64, runs the tests, checks the tag matches `src\app_version.h`, packages `LightAPM-v<version>-win64.zip` + `.sha256`, attests provenance and creates the GitHub release with generated notes. Confirm the workflow succeeds:
   ```powershell
   gh run list --workflow Release --limit 3
   gh release view v<version> --json name,assets,url
   ```
   If the workflow is unavailable and the release must be published manually:
   ```powershell
   gh release create v<version> "<out>\LightAPM-v<version>-win64.zip" "<out>\LightAPM-v<version>-win64.zip.sha256" ^
       --title "LightAPM v<version>" --generate-notes
   ```
5. Confirm `git status` is clean and release assets exist.

## Pitfalls

- Tag must be exactly `v<version>` matching `LIGHTAPM_VERSION_ANSI`; the workflow aborts on mismatch.
- `release-local.ps1` stops any running `LightAPM.exe` before rebuilding; rebuild then relaunch if the user wants the app open.
- Do not commit `build/`, `dist/`, `*.exe`, `*.res` or backups (see `.gitignore`).
- Keep all release notes, assets and docs in English; never expose local user paths or machine-specific configuration.
- Update README screenshots/GIF only with clean app captures (no desktop/user data in frame).
