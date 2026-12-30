# Ubuntu PPA preparation

The workflow prepares v0.4.0 for the existing hymalloc PPA. It does not sign
or upload packages. All builds and executable checks run on native GitHub
x86-64 and ARM64 runners.

The upstream source is pinned to commit
`5e28575421a92750a60537b18cd9e78c0572dcd7`. The published source archive must
match every tracked upstream file and mode. That archive is reused without
recompression as `hymalloc_0.4.0.orig.tar.gz`.

Four downstream revisions target jammy, noble, resolute and stonking:
`0.4.0-1~ppa1~SERIES1`. Only the Debian metadata is added. There are no
patches to the upstream source, tests or runtime.

Every native binary build runs `make check`, retains its actual status and
uses the unchanged upstream `tests/check-base.py`. Only its exact documented
retired-policy failures are accepted. Other failures, missing results and
crashes fail the package build.

Installed-package checks cover contents, SONAME, source instruction match,
exports, provider identity, default/1%/5% banners, opt-in behavior and
purge/reinstall. The unsigned source packages and checksums remain available
as workflow artifacts for local signing after review. Signing credentials
are never provided to GitHub.
