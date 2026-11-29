# Notices

## 1. Additional permission for Unreal Engine (GNU GPL version 3, section 7)

Copyright (C) 2026 the DovahKin authors.

DovahKin is licensed under GPL-3.0-or-later (see `LICENSE`), with this additional permission:

If you modify this Program, or any covered work, by linking or combining it with Unreal Engine (or a
modified version of that engine), containing parts covered by the terms of the Unreal Engine End User
License Agreement, the licensors of this Program (the DovahKin authors) grant you additional permission to convey the resulting
work. The Corresponding Source for a non-source form of such a combination shall include the source code
of this Program, but need not include the source code of the parts of Unreal Engine used.

This permission covers only code written for DovahKin by its own authors. Code from other people under
GPL-3 may not be added to this repo unless its authors grant the same permission. Unreal Engine itself
stays under Epic Games' own licence; none of it is in this repo.

## 2. Other people's code that parts of DovahKin are based on

A few small parts of the source follow code from the projects below ("used and edited" comments mark the
places). Their licences ask that these notices travel with the code.

### NifSkope (BSD 3-Clause)

Used in: `Source/DovahKin/DovahWorld.cpp` (billboard turn), `Source/DovahKin/NifFile.cpp` (shape scale).

```
Copyright (c) 2005-2014, NIF File Format Library and Tools.
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:
1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.
3. The name of the NIF File Format Library and Tools project may not be
   used to endorse or promote products derived from this software
   without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

### Community Shaders, `package/Shaders` only (MIT)

Used in: `Source/DovahKin/DovahLooks.cpp`, `Source/DovahKin/DovahWorldBuild.cpp` (fog, light, highlight
and water maths).

```
MIT License

Copyright (c) 2022 Ilya Perapechka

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

### xEdit / TES5Edit record definitions (MPL-2.0)

Record field names and layouts in `Source/DovahKin/GameFiles.cpp`, `Source/DovahKin/GameFiles.h` and
`Source/DovahKin/GameFilesRecords.cpp` (and the matching checks in `PexFile.cpp` and the DumpRefs files)
follow xEdit's `Core/wbDefinitionsTES5.pas` (and a few shared layouts in `Core/wbDefinitionsCommon.pas`); they are written fresh in C++. A few enum name tables are
taken as is from that file: the actor value names (`gdActorValueEnum`) and the form type map
(`wbFormTypeEnum`) in `Source/DovahKin/DovahNatives.cpp`, the LIGH flag and WTHR colour names in
`Source/DovahKin/GameFiles.cpp`, and the IMGS DNAM sky / blur radius names in `Source/DovahKin/DumpRefsWorld.cpp`. The tree LOD file layouts in `Source/DovahKin/DovahWorldBuild.cpp`
follow xEdit's `Core/wbLOD.pas`. No xEdit file is in this repo. Licence text:
https://www.mozilla.org/MPL/2.0/ . Source: https://github.com/TES5Edit/TES5Edit
