# Third-party notices

`FFB Co-op.exe` compiles in code that is not this repo's own. Each component below keeps its
licence's copyright and permission notice here, verbatim, as that licence asks. A PR that brings in
more code from elsewhere adds a section in the same shape: what it is, where it lives in this repo,
where it came from, and the licence text.

## TweetNaCl 20140427

- In this repo: `third_party/tweetnacl.c`, `third_party/tweetnacl.h`, unmodified (the ed25519 signature
  check, #21; `src/signature.cpp` supplies the `randombytes` it declares and never calls)
- From: <https://tweetnacl.cr.yp.to/software.html>, version 20140427 (sha256 of `tweetnacl.c`
  `02e65bc3013ff2168983365e55906bc783c4c7e0a60d8100f17bb303a17175c4`, of `tweetnacl.h`
  `43f29ad721d9927b747b0100ab4160c119e7bb180c7c98a66e4bf79d31244287`)
- Licence: public domain, by Daniel J. Bernstein, Bernard van Gastel, Wesley Janssen, Tanja Lange,
  Peter Schwabe and Sjaak Smetsers. <https://tweetnacl.cr.yp.to/>: "TweetNaCl is a self-contained
  public-domain C library". No notice is required; this section records where it came from.

## nlohmann/json 3.12.0

- In this repo: `third_party/json.hpp`
- From: <https://github.com/nlohmann/json>, tag `v3.12.0`, `LICENSE.MIT`

```text
MIT License 

Copyright (c) 2013-2025 Niels Lohmann

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Code ported from mewgenics-coop

### The gzip writer

- In this repo: `src/gzip.h` (a bug report's files are gzipped with it, #50)
- From: `Magto/mewgenics-coop` `src/core/mewcoop_gzip.h` at commit `73c248fb2` (2026-10-06; sha256 of that file
  `a8edc8e817045c73dba7232f777f089e1bfa17a8e3d42b188966350c56b2dcd5`), when that repo was under the MIT licence
  below. What changed is listed in the file's own header: the namespace, any bytes as input, and a hash chain
  one window long.
- Licence: that repo's `LICENSE` at the same commit:

```text
MIT License

Copyright (c) 2026 SanTertrust
Copyright (c) 2026 Martin Strålenhielm (github.com/Magto) for the changes made in
the Mewgenics Coop fork from 2026-09-07 on

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

A later PR that ports more of mewgenics-coop's code adds its own entry here in the same shape.
