# Third-party notices

The sources of mxl-srt-gateway are **MIT**, as in `LICENSE`, and stay MIT.

The program in the container image of `docker/Dockerfile` is under
**GPL-3.0-or-later**: it is linked with FFmpeg, which is built there with
`--enable-gpl` (for libx264 and libx265, both GPL-2.0-or-later) and
`--enable-version3`. Who passes the image on distributes GPL software. The MIT
sources do not become GPL by that; only the linked program does. The other parts of
the image have their own licences.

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
