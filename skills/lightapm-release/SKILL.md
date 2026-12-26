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
   The window title, `resources\LightAPM.rc` and `src\setup\setup.rc` VERSIONINFO consume this header. Also bump the manifest version in `src\setup\setup.manifest` to `<version>.0`.
2. **Build, test and package locally**:
   ```powershell
   .\scripts\build.bat
   .\scripts\test_installer.ps1
   .\scripts\release-local.ps1
   ```
   `build.bat` compiles `LightAPM.exe`, `LightAPM-tests.exe` and `LightAPM-Setup.exe` and runs the tests. `test_installer.ps1` prints `TEST_INSTALLER_OK` using sandboxed unattended installs (`--no-system`, no UAC or system registration). `release-local.ps1` rebuilds/tests and creates `dist\LightAPM-v<version>-win64.zip`, `dist\LightAPM-v<version>-Setup-win64.exe` and their `.sha256` files; pass `-BackupDir <dir>` only to also sync a backup copy. The zip contains `LightAPM.exe`, `README.md`, `LICENSE`, `scripts\`, `resources\`, `docs\screenshots\` and `src\`.
3. **Verify**:
   - `scripts\build.bat` ended with `TEST_OK` and `BUILD_OK`; `test_installer.ps1` ended with `TEST_INSTALLER_OK`.
   - Zip, setup exe and both `.sha256` files exist and match (`Get-FileHash`).
   - `git status` only contains intended release changes; no build artifacts, personal paths or test data.
4. **Commit, tag and publish** (only when explicitly requested):
   ```powershell
   git status --porcelain   # must list ONLY the intended release paths; stop and sort out anything else first
   git add src\app_version.h src\setup\setup.manifest   # plus any other intended release files, listed explicitly — never `git add -A`
   git commit -m "chore(release): v<version>"   # Conventional Commits, English, imperative, lowercase
   git tag v<version>
   git push origin main   # explicit release request authorizes the direct-to-main push (exception to the branch-first git rule)
   git push origin v<version>
   ```
   Pushing the `v<version>` tag runs `.github\workflows\release.yml`: it rebuilds with MSYS2 UCRT64, runs the tests, checks the tag matches `src\app_version.h`, packages `LightAPM-v<version>-win64.zip` + `.sha256`, attests provenance and creates the GitHub release with generated notes. Confirm the workflow succeeds:
   ```powershell
   gh run list --workflow Release --limit 3
   gh release view v<version> --json name,assets,url   # 4 assets: zip, setup exe, both .sha256
   ```
   If the workflow is unavailable and the release must be published manually:
   ```powershell
   gh release create v<version> "<out>\LightAPM-v<version>-win64.zip" "<out>\LightAPM-v<version>-win64.zip.sha256" ^
       --title "LightAPM v<version>" --generate-notes
   ```
5. Confirm `git status` is clean and release assets exist.

## Pitfalls

- Tag must be exactly `v<version>` matching `LIGHTAPM_VERSION_ANSI`; the workflow aborts on mismatch.
- `release-local.ps1` stops any running `LightAPM.exe` before rebuilding; do not run elevated installers/UAC or touch Desktop backup folders during automation.
- The setup is an all-users installer (`%ProgramFiles%\LightAPM`, UAC, auto-continue, unelevated launch from `Finish`); `test_installer.ps1` is the only installer test needed locally and does not touch the system.
- Do not commit `build/`, `dist/`, `*.exe`, `*.res` or backups (see `.gitignore`).
- Keep all release notes, assets and docs in English; never expose local user paths or machine-specific configuration.
- Update README screenshots/GIF only with clean app captures (no desktop/user data in frame).
