# Releases and CI

Releases follow the project's fast-moving, date-based scheme instead of
semantic versions:

```
yyyymmdd-iii      e.g. 20261209-001
```

* `yyyymmdd` is the release date in **Asia/Shanghai (UTC+8)**.
* `iii` is the third release of that day, starting at `001`.

## Cutting a release

```bash
git switch main
git pull
git tag 20261209-001
git push origin 20261209-001
```

Pushing a tag that matches `^[0-9]{8}-[0-9]{3}$` triggers
`.github/workflows/release.yml`, which:

1. checks out the repository including all submodules,
2. installs the JDK, Android SDK and NDK r29 (`29.0.14206865`),
3. builds the host toolchain and runs the host test suite,
4. cross-builds the runtime for `arm64-v8a` and `x86_64`,
5. downloads/merges the bundled OkHttp jar,
6. uploads a workflow artifact and creates a GitHub release with:
   * `jsruntime-<tag>-android.tar.gz` — both `libjsruntime.so` builds, the
     Java bridge jar, the OkHttp jar and the SDK headers,
   * `jsruntime-<tag>-okhttp.jar`,
   * `jsruntime-<tag>.sha256`.

Tags that do not match the scheme fail the workflow before publishing.
`workflow_dispatch` runs the same build without creating a release.

`ci.yml` runs the host build and `ctest --preset host` on every push to `main`
and on pull requests.
