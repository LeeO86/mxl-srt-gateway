# Third-party notices

The sources of mxl-srt-gateway are MIT, as in `LICENSE`.

The container image produced by `docker/Dockerfile` is **GPL-2.0-or-later**.
It is linked with libx264 (GPL) and libx265 (GPL). Shipping that image is a
distribution of those libraries under the GPL. The MIT sources do not become
GPL merely by sitting next to the Dockerfile; the binary in the image does.

Everything the image ships, with version, licence and source, is in
`THIRD_PARTY_LICENSES.md`. `docker/licenses.sh` writes that list while the image is
built; each image has its own in `/usr/share/doc/mxl-srt-gateway/`, and the licence
texts in `/usr/share/doc/`. The copy in this repository is from a build of the version
it names; renew it with

```bash
docker run --rm --entrypoint cat <image> /usr/share/doc/mxl-srt-gateway/THIRD_PARTY_LICENSES.md > THIRD_PARTY_LICENSES.md
```

Only in this repository, not in the image: doctest (MIT, `third_party/doctest`), for the
unit tests. The libsrt that CI takes from Ubuntu is built with GnuTLS and is also MPL-2.0.
