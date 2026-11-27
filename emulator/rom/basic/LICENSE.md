# BASIC for the Pico retro console: licences

`msbasic/` is Michael Steil's ca65 reconstruction of Microsoft BASIC for 6502
(https://github.com/mist64/msbasic, commit in `msbasic/UPSTREAM_COMMIT`),
licensed 2-clause BSD according to its README (`msbasic/README.md`). Changes
for this console are guarded by `.ifdef PICO`; the console's own files are
`pico_*.s` and `basic.cfg`.

The program is Microsoft BASIC for 6502, which Microsoft published under the
MIT licence (https://github.com/microsoft/BASIC-M6502). Its notice follows.

```
MIT License 

    Copyright (c) Microsoft Corporation.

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
    SOFTWARE

```
