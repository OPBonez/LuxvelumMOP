# Client 18414 — reverse-engineering evidence

This file is to the Mists of Pandaria port what the "Reverse engineering" sections of `README.md` are to the
3.3.5a build: every client address Luxvelum relies on, with the disassembly that establishes it. Code carries no
comments (`AGENTS.md`); the evidence lives here.

## Target image

The port targets the 64-bit Direct3D 11 client, as decided on 29 December 2026.

| | |
|---|---|
| Build | Mists of Pandaria 5.4.8 (18414) |
| Launched binary | `Wow-64-rebuffed.exe` |
| Machine | x86-64 (`IMAGE_FILE_MACHINE_AMD64`) |
| Preferred image base | `0x140000000` |
| `TimeDateStamp` | `0x539B64F3` |
| `DllCharacteristics` | `0x8140` — **`DYNAMICBASE` set** |
| Graphics backend | `CGxDeviceD3d11`, feature levels 11_0 / 10_1 / 10_0, `D3D11_SDK_VERSION` 7 |
| Reference install | `D:\Game Installs\Whitemane\Games\whitemane-18414` (GameFreedom) |

`Wow.exe` (x86) and `Wow-64.exe` (x64) both ship both backends, `CGxDeviceD3d` (Direct3D 9) and `CGxDeviceD3d11`.
The owner's `WTF\Config.wtf` sets `gxApi "D3D11"` and `Logs\gx.log` records `CGxDeviceD3d11::DeviceSetFormat()`
with shader model `5_0`, so the D3D11 path is the one in use.

### ASLR

Unlike the 3.3.5a client, which always loads at `0x00400000` and lets Luxvelum hold absolute addresses, this image
sets `DYNAMICBASE` and carries a `.reloc` section. **Every client address is stored as an RVA and resolved against
the running module base**; `src/mop/client_image_18414.h` holds the RVAs and `ClientImage18414` the resolution.
The absolute VAs quoted below are the preferred-base form, `0x140000000 + RVA`, and are for reading the evidence
only.

### `Wow-64-rebuffed.exe` against stock `Wow-64.exe`

The launcher starts the rebuffed binary, which is the stock image with 79 bytes changed in three runs:

| File offset | RVA | Change |
|---|---|---|
| `0x000230` | header | `c6 66` → `00 68` |
| `0x00040A` | `0x00100A` | `42 ba 2c 00` → `c2 66 e8 00` |
| `0x0E86AD0` | `0xE876D0` | 85 zero bytes → a stub opening `48 83 EC 28 E8 …` |

That is an entry-point redirection into an added stub, which loads `rebuffed.dll`; the import table is byte-identical
and `rebuffed.dll` then applies its own patches at run time, logging each to `Logs\rebuffed.log`. None of the three
runs falls inside the `CGxDeviceD3d11` code, so the addresses here hold for both binaries, which share the
`TimeDateStamp` above.

MD5: stock `bed40e3fd4567801237d9c422b566b9d`, rebuffed `903df742caaff6ea45d6b5328d6ea0e5`.

## Finding the D3D11 device

`Wow-64.exe` keeps the `__FILE__` strings of its asserts and the format strings of its graphics log. They anchor the
whole `CGxDeviceD3d11` class, which `tools/mop/` resolves by scanning the executable sections for RIP-relative
references to a string and mapping each reference to its enclosing function through the `.pdata` exception
directory, 76,510 functions with exact bounds.

| String | Enclosing function | RVA |
|---|---|---|
| `CGxDeviceD3d11\CGxD3d11Device.cpp` | four functions | `0x11E6E0`, `0x11E8D4`, `0x11EDBD`, `0x11F890` |
| `CGxDeviceD3d11\CGxD3d11Texture.cpp` | three functions | `0x12DBF0`, `0x12E883`, `0x12F6E0` |
| `CGxDeviceD3d11\CGxD3d11Shader.cpp` | one function | `0x1307E3` |
| `CGxDeviceD3d11\CGxD3d11State.cpp` | one function | `0x133394` |
| `CGxDeviceD3d11::DeviceSetFormat():` | `CGxDeviceD3d11::DeviceSetFormat` | `0x120520` |
| `d3d11.dll`, `dxgi.dll`, `D3D11CreateDevice` | `CGxDeviceD3d11::ILoadD3dLib` | `0x11D6F0` |

### `CGxDeviceD3d11::ILoadD3dLib` — RVA `0x11D6F0`

```
14011D6F0  sub   rsp, 0x28
14011D6F4  mov   eax, dword [rip+0x1181F06]        ; loadedOnce   0x14129F600
14011D6FE  mov   dword [rip+0x1181EFC], eax
14011D706  jne   0x14011D7DE
14011D70C  lea   rcx, [rip+0xD8C9D5]               ; "d3d11.dll"
14011D713  call  qword [rip+0xD6B2CF]              ; LoadLibraryA
14011D719  mov   qword [rip+0x1181EE8], rax        ; hD3d11Dll    0x14129F608
14011D73D  lea   rcx, [rip+0xD8C944]               ; "dxgi.dll"
14011D744  call  qword [rip+0xD6B29E]              ; LoadLibraryA
14011D74A  mov   qword [rip+0x1181EBF], rax        ; hDxgiDll     0x14129F610
14011D76E  mov   rcx, qword [rip+0x1181E93]        ; hD3d11Dll
14011D775  lea   rdx, [rip+0xD8C8A4]               ; "D3D11CreateDevice"
14011D77C  call  qword [rip+0xD6B276]              ; GetProcAddress
14011D782  mov   qword [rip+0x1181E8F], rax        ; pfnD3D11CreateDevice   0x14129F618
14011D7A6  mov   rcx, qword [rip+0x1181E63]        ; hDxgiDll
14011D7AD  lea   rdx, [rip+0xD8C7FC]               ; "CreateDXGIFactory1"
14011D7B4  call  qword [rip+0xD6B23E]              ; GetProcAddress
14011D7BA  mov   qword [rip+0x1181E5F], rax        ; pfnCreateDXGIFactory1  0x14129F620
14011D7DE  mov   eax, 1
14011D7E7  ret
```

The client reaches Direct3D 11 through four globals, not through an import thunk. The error string says
`CreateDXGIFactory`, but the symbol fetched is `CreateDXGIFactory1`.

| Global | RVA | Holds |
|---|---|---|
| `kLoadedOnceRva` | `0x129F600` | the guard that makes the loader run once |
| `kD3d11ModuleRva` | `0x129F608` | `HMODULE` of `d3d11.dll` |
| `kDxgiModuleRva` | `0x129F610` | `HMODULE` of `dxgi.dll` |
| `kD3d11CreateDeviceRva` | `0x129F618` | `PFN_D3D11_CREATE_DEVICE` |
| `kCreateDXGIFactory1Rva` | `0x129F620` | `CreateDXGIFactory1` |

Every use of those globals lies in the `CGxDeviceD3d11` code:

| Global | Read or called from |
|---|---|
| `pfnD3D11CreateDevice` | `call` at `0x11BD78` (in `0x11BD10`) and `0x11EEC3` (in `0x11EDBD`) |
| `pfnCreateDXGIFactory1` | `call` at `0x11D848`, `0x11E2E4`, `0x11ED79`, `0x11F8F4` |
| both | cleared together in `0x11BCC3`, re-read in `0x11F890` |

**This is the port's hook point.** Writing a wrapper's address into `kD3d11CreateDeviceRva` intercepts device
creation without a trampoline, a vtable patch or any knowledge of the client's object layout — the same doctrine as the 3.3.5a build's `GetProcAddress` IAT slot
(`engine::kGetProcAddressSlot`), with the client's own indirection taking the place of the import table.

### `CGxDeviceD3d11::IUnloadD3dLib` — RVA `0x11BCB0`

```
14011BCB0  sub   rsp, 0x28
14011BCB4  dec   dword [rip+0x1183946]            ; loadedOnce
14011BCBA  jne   0x14011BD08                      ; still referenced, nothing to do
14011BCBC  mov   rcx, qword [rip+0x1183945]       ; hD3d11Dll
14011BCCF  call  qword [rip+0xD6CD1B]             ; FreeLibrary
14011BCD5  mov   qword [rip+0x118392C], rbx       ; hD3d11Dll    = 0
14011BCE8  call  qword [rip+0xD6CD02]             ; FreeLibrary
14011BCEE  mov   qword [rip+0x118391B], rbx       ; hDxgiDll     = 0
14011BCF5  mov   qword [rip+0x118391C], rbx       ; pfnD3D11CreateDevice   = 0
14011BCFC  mov   qword [rip+0x118391D], rbx       ; pfnCreateDXGIFactory1  = 0
```

**`loadedOnce` is a reference count, not a one-shot flag.** `ILoadD3dLib` increments it and does the real work
only when it was zero; `IUnloadD3dLib` decrements it and frees the libraries and clears all four pointers only when
it reaches zero. The name used here keeps the sense the load side gives it.

This decides how the port installs itself. Taking the count from 0 to 1 and filling the four globals in its place
does two things at once:

- `ILoadD3dLib` then returns early and never overwrites the wrapper pointer;
- `IUnloadD3dLib` can never reach zero on the client's own balanced calls, so a device reset or a teardown cannot
  free the libraries or clear the wrapper.

The reference the port holds is what pins the hook. `tools/mop/verify_offsets.py` guards the bytes this depends on.

### Device creation — RVA `0x11EDBD`

```
14011EE8D  mov   dword [rsp+0x30], 7               ; D3D11_SDK_VERSION
14011EE99  mov   rcx, qword [r13+0x29B0]           ; pAdapter, from the device object
14011EEA0  lea   rax, [rbp-0x10]
14011EEA9  mov   dword [rbp-0x10], 0xB000          ; D3D_FEATURE_LEVEL_11_0
14011EEB0  mov   dword [rbp-0x0C], 0xA100          ; D3D_FEATURE_LEVEL_10_1
14011EEB7  mov   dword [rbp-0x08], 0xA000          ; D3D_FEATURE_LEVEL_10_0
14011EEBE  mov   qword [rsp+0x20], rax             ; pFeatureLevels
14011EEC3  call  qword [rip+0x118074F]             ; pfnD3D11CreateDevice
14011EEC9  test  eax, eax
14011EECB  js    0x14011F0C3
14011EED1  mov   edx, dword [rsp+0x60]             ; the feature level obtained
14011EED5  cmp   edx, 0xA000
```

`rsi` carries `ppDevice` and `r14` `ppImmediateContext`: the failure path at `0x11EEF8` and `0x11EF09` releases both
through `vtable+0x10`, `IUnknown::Release`. `r13` is the `CGxDeviceD3d11` instance, which holds the DXGI adapter at
`+0x29B0` and takes a result at `+0x299C`. On a 10_0 level with multisampling the client logs
`Failed to create D3D 10 Device with Multisample…` and gives up.

Because the wrapper takes `ppDevice` and `ppImmediateContext` from the call itself, the port needs no offset into the
`CGxDeviceD3d11` instance to reach the device, the context or, through `IDXGIDevice`, the swap chain.

## What the client does at startup, observed in the game

The first run of the Stage 0 build on the owner's client, 29 December 2026, 21:03. `Logs\Luxvelum.log` beside the
client's own `Logs\gx.log`:

| Time | Luxvelum | `gx.log` | Reading |
|---|---|---|---|
| 21:03:10.284 | hook installed, references 1 | | installed long before the client wanted Direct3D |
| 21:03:16.637 | call 1, `ppDevice` null, flags `0x1` | `D3d11AdapterInfer()` | a capability probe, not a device |
| 21:03:16.849 | | `DeviceSetFormat`, `D3D11 Device Destroyed` | |
| 21:03:17.056 | call 2, device `0x391AFC0`, flags `0x1` | `Shader Model: 5_0`, `Caps:` at .059 | **the rendering device** |
| 21:03:18.257 | call 3, device `0x1277CBB0`, flags `0x0` | `GxAdapterFormats():` at .257 | a throwaway, for enumerating formats |

Three facts follow, and each one corrects an assumption the port had made.

**The image really is relocated.** The client attached at base `0x7FF655080000`, not at its preferred
`0x140000000`. Every address had to be resolved against that base; the absolute addresses the 3.3.5a build uses
would have pointed into nothing. `DYNAMICBASE` is not theoretical on this client.

**`D3D11CreateDevice` is called three times, and only one call makes the rendering device.** The first passes a null
`ppDevice`, which is the documented way to ask what the adapter supports without creating anything; a wrapper that
treats every call as a device captures a null. The third coincides to the millisecond with `GxAdapterFormats()` and
is discarded once the formats are read. Taking the last call, or the first, captures the wrong device.

Which call is the renderer cannot be told from the arguments alone — calls 2 and 3 differ only in
`D3D11_CREATE_DEVICE_SINGLETHREADED`, and the client's own log is what distinguishes them here. The port must
therefore identify the rendering device by the device the swap chain is created on, through
`CreateDXGIFactory1` and `IDXGIFactory::CreateSwapChain`, rather than by the order or the flags of these calls.
Until then the capture keeps the last device that was actually created and ignores the probes.

**The client ran normally with the DLL in it.** It reached the realm, created and destroyed its devices and shut
down without a crash, and nothing rejected the injection on this run.

## Which device renders, settled

Stage 1 answered the question the device calls had left open, in the game on 29 December 2026:

```
21:31:19.318  call 1 was a capability probe, feature level 11_0, flags 0x1
21:31:20.627  call 2 created device 0x4531750, context 0x4532AD8, flags 0x1
21:31:20.637  swap chain 1 is 0x85C4AA0 on device 0x4531750, window 0x1A0C18, 2384x1490, format 28, 1 sample(s)
21:31:21.737  call 3 created device 0x889E8E0, context 0x889FC68, flags 0x0
```

The swap chain is made on the device of **call 2**, and no swap chain is ever made on call 3's device. That is the
same device the client's own `gx.log` attributes its `Shader Model: 5_0` and `Caps:` lines to, ten milliseconds
later — two independent routes to the same answer, one of them available at run time.

A port that kept the last device created would have taken `0x889E8E0`, which never presents a frame. Identify the
rendering device by the device its swap chain is created on, and by nothing else.

The client made exactly one swap chain on this run, called `ResizeBuffers` on it once before the first frame, and
destroyed a device at `21:31:19.928` between the probe and the rendering device — before Stage 1 had built
anything, but a reminder that resources must not outlive the device that owns them.

### The image base moves every launch

| Run | Base |
|---|---|
| 29 December, 21:03 | `0x7FF655080000` |
| 29 December, 21:31 | `0x7FF676840000` |

Two launches of the same binary, two different bases, neither the preferred `0x140000000`. Addresses are RVAs.

## Depth, as the client already provides it

Stage 2 set out to make the client's depth buffer readable and found it readable already. Every depth-stencil the
client creates, in the game on 29 December 2026:

| Depth-stencil | Size | Format | Bind flags | What it is |
|---|---|---|---|---|
| 1 to 4 | 2384x1490 | 44, `R24G8_TYPELESS` | `0x48` | the scene depth, remade on every resize |
| 5 | 128x128 | 44 | `0x48` | a small shadow or cube face |
| 6 to 10 | 2048x2048 | 44 | `0x48` | the shadow map cascades |

`0x48` is `D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE`, and the format is already typeless. The client
asks for readable depth itself, which its own `SSAO` setting explains: screen-space occlusion has to read depth.

So on this client the port needs no retyping at all. It still hooks `CreateTexture2D`, because a client with SSAO
off may well ask for a plain `D24_UNORM_S8_UINT` buffer with no shader binding, and because
`CreateDepthStencilView` must then be fixed up; but on the owner's settings every depth-stencil takes the path
that only records what the client already made.

**Scene depth is the one whose size matches the swap chain.** The shadow maps are square and the scene depth is
not, so size alone separates them, and it matched exactly: 2384x1490 against a 2384x1490 swap chain.

**The scene depth is remade often.** Four 2384x1490 buffers appeared in one session, each after a
`ResizeBuffers` — three of them while the window was simply being used. Anything holding a depth texture must
expect it to be replaced repeatedly within a session, and must not accumulate the old ones: the port tracks only
buffers shaped like the swap chain, and releases a tracked buffer as soon as one of the same size supersedes it.

## The device context's vtable is rewritten by the Direct3D runtime

Hooks placed in the immediate context's vtable do not all stay there. In a run of 26,700 frames, the hooks on
`DrawIndexed`, `Draw`, `DrawIndexedInstanced` and `ClearDepthStencilView` were gone by the first check, while
`OMSetRenderTargets` was still in place in all 89 checks.

Resolved against Microsoft's public symbols for the installed `d3d11.dll`, the replacing addresses are the exact
starts of runtime functions:

| Slot | RVA in `d3d11.dll` | Function |
|---|---|---|
| 12 | `0x1535A0` | `CContext::TID3D11DeviceContext_DrawIndexed_<1>` |
| 13 | `0x153540` | `CContext::TID3D11DeviceContext_Draw_<1>` |
| 20 | `0x1531B0` | `CContext::TID3D11DeviceContext_DrawIndexedInstanced_<1>` |
| 53 | `0x19BCD0` | `CContext::TID3D11DeviceContext_ClearDepthStencilView_<1>` |

Traced later in the same file: `Set-` and `UnsetAmortizedAcquireResourceOperations11` write slots 12, 13, 20, 21, 38 to 42,
the draws and dispatches; the two `RenderOperations11` functions slots 46 to 54, 57 and later ones, the copies,
updates and clears; `UnsetAmortizedShared10and11` slots 14, 15 and 27 to 29, `Map` and `Unmap` among them. None of them
writes slot 24, `IASetPrimitiveTopology`, or 33, `OMSetRenderTargets`.

The runtime carries up to 14 variants of each method, including `_Amortized` ones, and functions such as
`CContext::SetAmortizedRenderOperations11` and `UnsetAmortizedRenderOperations11`. The reading that it swaps
variants in and out of the table as its state changes rests on those names and addresses; the swap itself was not
traced. There is no evidence that `rebuffed.dll` or the client's scanners touch the table.

Consequences:

- A count taken from a hooked draw slot is not a count of the client's draws. The low totals of earlier runs mean
  nothing about which draw call the client uses.
- Scene depth is therefore selected without draw hooks. At each `OMSetRenderTargets` the outgoing depth buffer is
  sampled on probe frames, and the copy is taken at the last point where it still holds the scene.
- Hooks that must stay are checked at every Present, and adopt whatever variant the runtime put there.

## Camera scans before 30 December covered the login screen only

The constant scan ran for 240 frames after launch, about four seconds, and ended more than a minute before the
world loaded. Its result, every view matrix at the origin, says nothing about the world camera. The scan now
repeats through the session.

## The scene depth's life within a frame

Measured in Elwynn Forest, by sampling the depth buffer at every `OMSetRenderTargets`: a world frame has 16 or 17
target changes away from the scene depth. The first eight or nine find it empty, the rest find it fully covered,
and it is empty again at Present. The client clears it after the last change, before Present. Reading it at Present
therefore gives an empty buffer in the world, and a full one at character select, where no such clear happens.

The extra change comes at the start of the frame, so the last useful index moves between 15 and 16. The copy is
taken at both.

## The world uses the first 94% of the depth range

Unprojecting the depth buffer with the projection alone puts the whole near scene within a few yards. The buffer
is divided by the viewport's depth range, as it was in 3.3.5a, where `renderer.cpp` allows for it.

Measured from a screenshot in Camp Narache, along the line `y = -250`, whose distance is known at each pixel from
the camera alone: with the near range ending at 0.94, the ground under the line is level to 0.08 yards over 31
points; at 0.935 the spread is 0.78, and at 0.93 it is 6.0. Distant mountains lie beyond 0.94, and how their depth
maps to distance is not established.

`mop::SampleDepthRange` reads the viewport on probe frames and takes the range the client uses most. 0.94 stands in
until one has been seen.

In the game the viewport was read as 0 to 0.94, confirming the measurement.

## Where the world ends and the interface begins

Every world frame mapped in Mulgore ends the same way: the back buffer with the scene depth, then three passes on
quarter-size targets (596x372 for a 2384x1490 screen), then the back buffer again. The quarter-size passes are
taken to be the full-screen glow. A fog drawn at the return to the back buffer before them missed the lake and the
fading trees, so those are drawn in the last span before the quarter-size step.

The step to the first quarter-size target is therefore the landmark: the depth is copied and the fog drawn just
before it. Counting target changes does not work, since a frame has 40 to 43 of them. With the glow switched off
the landmark should be missing, and the pass falls back to counting.

### The glow step works from a copy taken before the landmark

A fog drawn at the landmark was logged as drawn in every frame and yet never appeared: two screenshots from the same
spot, one with the fog on and one with it off, had equal colours at every sampled point except the moving water.

The function around RVA `0x12E47B` to `0x12E6B8` takes the swap chain's buffer, resolves it when it is multisampled,
and copies it into a texture with `CopyResource` (`0x12E63C`) or `CopySubresourceRegion` (`0x12E6A4`). The reading is
that the glow step copies the finished scene this way before it binds its first quarter-size target, and then paints
that copy back over the screen, which discards anything drawn in between.

`src/mop/scene_copy.cpp` therefore notes the last copy taken from the back buffer in a frame and repeats it once the
fog is on. Should the hook miss the copy, the texture the first quarter-size pass read is refilled instead. The log
gives the mean colour of one row before the fog, after it and at the end of the frame, so the result can be read
without a screenshot.

Confirmed in the game: the fog now survives to the end of the frame, by the log's measurements and in screenshots.
The copy hook never saw a copy, so every frame went through the second route, the texture bound to the first
quarter-size pass. That texture is remembered and filled before the pass from the following frame on, so that the
glow is made from the fogged picture too.

## The time of day can be read from the light

The light's elevation follows a table that runs from 20 degrees at 06:00 to 37 degrees at 12:00. Read as a straight
line, it gave the server's clock to 2.7 minutes at 09:06 and 4.9 minutes at 09:47. Only the morning has been
checked. An elevation occurs twice a day, so its direction of change must decide which.

## The client writes matrices in both conventions

Some buffers hold the projection with its unit term at `m[14]` and its near-plane term at `m[11]`, with translation
in the view's last column. The frame buffer below holds the transpose of that. In the world the projection is `1.2266 1.9626 1.0002 -0.2000`: a vertical field of
view of 54.0 degrees and a near plane at 0.2. A camera position, `-8927.37 -122.11 89.12`, was found near
Northshire Abbey.

## The frame buffer: camera, light and fog in one place

A 512 byte constant buffer, written about four times a frame, carries most of the fog's inputs. Offsets, with
values from Northshire Abbey on 30 December 2026:

| Offset | Content | Value | Standing |
|---|---|---|---|
| 0, 336 | near fog colour | `0.333 0.478 0.498` | matched the haze by eye in Mulgore |
| 16 | direction towards the light, world space; not where the sun is drawn | `0.6188 0.6188 0.4840` | cross-checked |
| 80 | view matrix, rotation only, row-vector | | cross-checked |
| 144 | projection, near 0.2 | `1.22663 1.96261 1.00015 -0.200031` | cross-checked |
| 208 | view times projection | | cross-checked |
| 272 | camera position | `-8869.91 -110.18 90.59` | cross-checked |
| 288 | far fog: slope, offset, exponent | `-1/1300 1 8.5` | inferred |
| 304 | far fog colour | `0.129 0.329 0.329` | inferred |
| 320 | near fog: slope, offset, exponent | `-1/210 0.952 5` | inferred |
| 352 | near and far plane, then two unknown | `0.2 1300 -5.318 5` | inferred |
| 384 | viewport size and its reciprocal | `2384 1490` | matches the swap chain |

Cross-checked means: the product at 208 equals 80 times 144 to 6e-6, the rotation is orthonormal to 1e-6, the
camera agrees with views written elsewhere, and the light agrees to four decimals with a view-space copy in
another buffer once the view is undone. Inferred means the numbers fit the reading and nothing more.

The view is relative to the camera: it has no translation, and the camera's position travels beside it.

`mop::OfferFrameBuffer` recognises the buffer by its contents, chiefly that product, so it does not depend on a
resource pointer. The inputs are latched when the depth copy is taken, so both describe the same moment.

### Some frames never write it

Behind or inside a tent in Camp Narache, and at one spot in Northshire, the client draws a shorter frame: the scene
depth is bound for 9 or 10 target changes instead of 15 to 17, and the 512 byte buffer above is not written. The fog
vanished there once its inputs were 60 frames old.

A 1024 byte buffer is written in both kinds of frame, 28 times a frame in the short one and 426 in the long one:

| Offset | Content |
|---|---|
| 0 | view matrix, column-vector, with the world translation in its last column |
| 128 | the same rotation without the translation |

Over 38340 writes with the camera at rest its first matrix did not change, so no other camera passes through it
there. The camera rebuilt from it matches the position written elsewhere to the rounding of the log.
The projection follows at 64. In the game the fog stayed on behind the tents once this buffer stood in.

### The frame buffer's camera can be out of date

With the camera at rest both buffers agree to 0.0005 yards. While the player moved they differed by up to 2.34 yards
and 0.35 in the view matrix, and the frame buffer held up to four cameras within one frame. The user saw a slight
flicker when moving in that build, which took the frame buffer's last write.

The 1024 byte buffer is written for the objects themselves, so its camera is taken to be the one the depth buffer was
drawn with. `mop::LatchFrameInputs` now always takes the camera written most often to that buffer before the glow
step, and only the fog and the light from the frame buffer.

With that build the user reported the flicker gone. The log showed how rare the difference is: 3 of 3813 compared
frames, about one in twenty seconds of play. In none of them did the frame buffer hold the previous frame's camera, so
the idea that it lags by one frame is wrong, and where its odd camera comes from is not established. The fog colour
never moved, so its smoothing played no part. The frame buffer was missing in 923 of 4736 frames around the tents, and
the fog was drawn in all of them.

### The camera written most often is not always the world's

On the Wandering Isle, looking up from a rock with few objects in view, the fog lost the sun's glow and the shafts at
some angles (30 December 2026, screenshots at 22:27:07 and 22:27:27 from one spot). The log showed the fog's camera at
`-612.59 124.27 -194.59` looking along `-0.704 -0.637 -0.313`, with the character still at `1475 3459 184`. Only 8
writes to the 1024 byte buffer held three cameras in those frames, and that one had the most. Its position plus the
real one always gave `862.9 3583.7 -11.0` and its direction was the opposite of the real one, so it is the view seen
from a space mirrored through a point. Which object it belongs to is not established. The game's own camera, which had
agreed in 18209 of 18209 frames before, disagreed in about 11900 of the next 22000.

Two rules now guard the choice. A view whose rotation has a positive determinant is dropped: the client's world views
all turn a right-handed world left-handed. And among the cameras left, the ones that agree with the game's own come
first; if none does, the game's own is used as long as it has agreed lately, and after about five frames of
disagreement the camera written most often again. A test with the logged numbers, run on both versions of the code,
chose the real camera in 0 of 300 frames before and in 300 of 300 after. In the game the owner then saw the shafts stay,
and the game's own camera agreed in 32931 of 32931 frames. 189486 writes held a mirrored camera in three and a half
minutes, all dropped by the first rule.

## The map, the zone and the clock

Four integers in the client's data, found through its Lua functions. In the game on 30 December 2026 the map read 1
in Mulgore and 0 in Elwynn, the zone 12 in Elwynn, and the clock 14:41 when the player's own showed 14:41. The
sub-area id is not read yet:

| RVA | Holds | Evidence |
|---|---|---|
| `0x14A21E0` | instance map id | `GetInstanceInfo` (`0x7C1300`) returns it as its eighth value; its only writer is `0x7C06EC` |
| `0x14A214C` | zone id (`AreaTable`) | written by `0x7CCF5A`, returned bare by `0x7CCF00`; the fallback in `GetZonePVPInfo` |
| `0x14A2150` | sub-area id (`AreaTable`) | written by `0x7CCF60` beside the zone; what `GetZonePVPInfo` (`0x7C2680`) tries first |
| `0x135F014`, `0x135F010` | server hour and minute | `GetGameTime` (`0x755AE0`) pushes both; the structure is filled through `0x38578C` |

`verify_offsets.py` checks the instructions that write them. `world_state.cpp` reads them once per drawn frame,
refuses values outside their ranges, and runs the time on between two minutes so that the fog does not step.

### The zone fog agrees with the 3.3.5a build

The layer conversion in `zone_fog.cpp` was recomputed in Python from `fogdata.bin` and compared with the lines the
3.3.5a build logged on the owner's settings, before the pass was built:

- Mulgore, 09:47, light 201, clear: density .000120 and .000600, curves 3.55^3 and 3.00^1, diffuse and emissive
  colours, heights and falloffs all agree to the log's rounding
- Elwynn, 09:56, light 16849, storm: density .003000, curve .41^1; opacity at 10, 25, 50 and 100 yards .02 .04 .07
  .14 against the logged .02 .04 .08 .15
- 16 march steps give the same opacity as 2,000, so the pass runs at full resolution without jitter or history

The owner's Elwynn reference pictures were taken in that storm. In clear weather the same place is about half as
thick, .08 at 100 yards, and warmer. The pass follows the weather since the sky below was found.

The match of the sun's scattering to the client's own direct light (.75 in Mulgore, 1.00 in Elwynn on 3.3.5a) and the
allowance for the client's glow were added later, see the sky below. The thinner fog
indoors and fog under water followed.

### The first zone fog flickered

The user found its look correct and saw a flicker, which a picture then showed to be a cone of pure white filling
part of the screen at certain angles. The pass took .94 to
1.11 ms of the graphics card at 2384x1490. The log samples its inputs every few seconds and showed them steady, which
says nothing about single frames. `input_watch.cpp` now compares every input over three drawn frames and logs those
that leave and return. Ctrl+F10 swaps the zone fog for the simple one in the game.

**The light at offset 16 is not always a light.** In 34 of the 114 frames the log sampled it held `0 3.7736 0`, and once
each `1 -1 0` and `0 25.794 0`. All of them were frames in which the 512 byte buffer was not written, with the camera
close to a tree: the pass went on using the last write, whatever that had held. A direction longer than 1 takes the
phase function's denominator below zero, where its guard returns a million times the glow.

`KeepTrustedLight` now takes only vectors of length 1, and a direction more than 5 degrees from the known one only
after 30 writes agree. The shader clamps the cosine as well. The far plane, suspected first, held still over
52,680 watched frames, apart from one step on entering the world, so that change was taken back.

The user reported both the white cone and the flicker gone in the build with that check.

## The sky: storm, drawn sun and time of day

`0x164C0D8` points to a holder whose first field is the `DayNight` object, `0x8B8` bytes. The client clears the pointer
in `0xCA93C0` before it frees the holder. Found by static analysis from the string `Weather changed to %d, intensity %f`
and from the sun's texture names. Read in the running client on 30 December 2026: the drawn sun matched its computed
path.

| Offset | Holds | Evidence |
|---|---|---|
| `0x10` | time of day, 0 to 1 | what the sun's path is evaluated at in `0xCACD50` |
| `0x18` | centre of the sky, the camera's position | added to the sun and the moon in `0xCACD50` |
| `0x30` | the camera's look direction | `0xCABF94`, from `0x1AA8` of the scene object |
| `0x3C` | `LiquidType` id of the liquid the camera is in, 0 in air | set in `0xCABF80`, from `0x9DAB80` |
| `0x40` | yards from the camera up to that liquid's surface | the same |
| `0x58` | storm, 0 to .25 | stored by `0xCAC040` for the weather's update at `0x9C0770`: its strength times a second blend |
| `0xE4` | indoor blend, 0 outdoors to 1 well inside | `0xCAC568`: the value at `0x1AC` times .04, held to 0..1 |
| `0x174` | set in a building | `0xCAEF90`, from the camera fog query's result |
| `0x1A8` | set in a closed room | `0xCAF00D`, from the same query |
| `0x1AC` | how far inside | same setter, 0 without a building |
| `0x1B0` | ambient light, `0xAARRGGBB` | first colour of the blended light, filled by `0xCB1DB0` from the light data's `0x10` |
| `0x1B4` | direct light, `0xAARRGGBB` | second colour of the blended light, from the light data's `0x0C` |
| `0x1BC` to `0x1CC` | the sky's five colours, top to horizon | the same function, from `0x14` to `0x24` of the light data |
| `0x1D4` | the sun disc's colour | from `0x2C`, read at `0xCB24D9` and stored at `0xCB258C` |
| `0x1E8`, `0x1EC` | the sea's colour, near and far | from `0x40` and `0x44` |
| `0x1F0`, `0x1F4` | the rivers' colour, near and far | from `0x48` and `0x4C` |
| `0x208` | glow, 0 to 1 | returned by `0xCA8860`, whose only caller hands it to the glow effect |
| `0x6B8` | the drawn sun, world position | written in `0xCACD50` |
| `0x6E0` | the drawn moon, world position | written in `0xCACD50` |

`0xCA9900` takes the sun between .2222 and .8194 of the day, 05:20 to 19:40, and the moon otherwise.

The moon's height comes from the table `0xCACEA3` fills: 10 degrees below the horizon from 04:00 to 21:30, up to 55 by
23:55 and down again from 00:05. It is above the horizon from about 21:52 to 03:24. The log read the same place below
the horizon at 19:44 and 20:01.

The weather itself is at `0x28` of the world object at `0x1573150`: strength at 0, type at `0x20`.

**The client hides the sun and the moon in a storm.** `0xCAF0BA` stores the storm, 0 to 1, at `0xC0`, and `0xCAED47`
sets the opacity of both, of their flares and of a third body to `255 * (1 - storm)`: the bytes `0x6C7`, `0x6EF`,
`0x54F`, `0x617` and `0x717`. In a full storm neither is drawn. The user noticed it in Elwynn's rain, 30 December 2026.

**A storm of .25 is a full storm.** `0x9C0713` limits the strength that feeds the sky to .25 (`0xE92B14`); anything
above only adds rain. `0xCAF09A` multiplies the stored value by 4 (`0xE9F0F4`) and stops it at 1 before the client
blends its own lights. The first build with the storm took .25 as a quarter, so in Elwynn rain the fog stayed warm:
the log read `storm 0.25` with the second layer at density .001746, against .003000 in the 3.3.5a storm. The fog now
scales it as the client does.

**The sun burnt out to white without two allowances of the 3.3.5a build.** In clear weather at 15:48 the glow lay on
the drawn sun as a white disc about 500 pixels wide in a 2392 pixel picture. Two parts of the original had been left
out: the sun's scattering is scaled by how bright the client's direct light is against the fog data's own, and fogged
pixels are darkened by what the client's glow adds to them afterwards. The glow is fed as in 3.3.5a: `0x7B1795` reads
it, turns it into a byte, and `0xD04380` stores it as the alpha of the last pass beside the blur's share in the three
colours. That the shader still computes `lerp(screen, blur, share) + glow * blur^2` is taken from 3.3.5a and was not
read from the MoP shader. The allowance applies only where the glow step follows the fog.

**The 3.3.5a rule for the light match fails on this client.** With it the glow all but vanished: at 16:04 in Elwynn
the log read a direct light of .31 .21 .14 against .94 .65 .39 in the fog data, a match of .09. The value is right, as
`LightData.dbc` holds 80 54 34 for that light at 16:00. The zones were relit after 3.3.5a, whose table has 255 124 0
there; the ambient light rose from 103 113 138 to 137 146 166. Of 345 light parameter sets in both clients, 215 have
the same direct light at 16:00, so the scale did not change, but a quarter fell below .69 of the old one.

The match now counts direct and ambient light together and stops at .75. Compared with what 3.3.5a gives from its own
tables, over 1224 samples of the fog data's lights on the two old continents between 08:00 and 18:00:

| Rule | Mean difference | Off by more than .25 |
|---|---|---|
| direct light alone, as in 3.3.5a | .447 | 65% |
| direct and ambient, no floor | .182 | 30% |
| direct and ambient, at least .75 | .114 | 4% |

In Elwynn it gives .75 at 16:00 and 1.00 at midnight, as 3.3.5a does.

**The shading light is not the sun.** The sun's path, evaluated from the client's own tables, puts it 42 degrees up at
15:14, when the light at offset 16 of the frame buffer stood at 28. The first zone fog glowed around that light, 14
degrees below the sun. Both have the same bearing. The fog now takes the drawn body, as the 3.3.5a build does, and the
light only when the sky cannot be read.

## Indoors

`0x9E3CE0` is the client's camera fog query, the counterpart of `0x7A11C7` on 3.3.5a. It walks the building's groups the
camera stands in (count at `0x118`, ids at `0x11C`, building at `0x108`), skips those with a bit of `0x48` in their
flags at `0x78`, which are open to the sky, and keeps the smallest distance from `0xA3A9E0`. `0x9D0E45` calls it each
frame and `0xCAEF90` stores the result in the sky object. `0xCAC534` multiplies the distance by .04 (`0xEAD524`), so
the blend is full 25 yards inside, and the client mixes its own fog towards the building's fog by it, only with both
`0x174` and `0x1A8` set.

The fog follows the 3.3.5a rule on that blend: density times `1 + (InteriorDensity - 1) * blend`, and the sun's
scattering times `1 - blend`. The simple fog, which draws in places without fog data, follows it as well. In a small house
the blend stays below 1, so more than `InteriorDensity` of the fog remains. The rule goes by the camera, so a view out
of a door is thinned too, as on 3.3.5a.

**First run, 30 December 2026.** In the Goldshire inn the blend reached .42, so .64 of the fog was to remain. The user
saw a very slight jump at times on the way in. The log showed two causes. The blend itself changed by more than .05
within one frame ten times, as it does when the camera passes a wall or changes room; it is now eased over .35 seconds.
And deep inside neither the 512 nor the 1024 byte buffer was written, so after 60 frames on an old camera the fog went
out: from 17:56:47 on, 1800 of 1800 frames were refused for want of a camera. The screenshot of the inn was taken in
that state and shows no fog.

**The game's own camera.** `0x9E0CE0` takes the camera's position and the point it looks at, and keeps the position at
`0x1A90` and the normalised direction between them at `0x1AA8`. `0x9D1280` calls it and then `0x9D0D90`, which hands
both to the sky object, `0x18` and `0x30`, in the same frame. `mop::LatchFrameInputs` builds a view from them, without
roll, when a frame carries no other camera, and keeps the last known projection. It does so only while that camera
agrees with the captured one in the frames that have both, to .05 yards and .005 in the view, and while the byte
`IsPlayerInWorld` reads, `0x14A2076`, is set. The log counts both.

The second run, the same day: that camera agreed in 16601 of 16601 frames and stood in for 7682 more, and once in the
world no frame was refused for want of a camera. The blend reached 1.00 in the inn, with .15 of the fog kept, and the picture
measurements show the fog drawn there. The eased blend never moved by .05 in a frame, and the user saw no fault.

## Under water

`0x9DAB80`, reached through `0x9CE300`, finds the liquid the camera is in and keeps its `LiquidType` id at `0x1C5C` and
the height of its surface over the camera at `0x1C60` of the scene object. `0x9D0D90` hands both to the sky object
through `0xCABF80`, at `0x3C` and `0x40`, in the same frame as the camera.

The id is a row of `LiquidType.dbc`, whose bank tells water and ocean (0 and 1) from magma (2) and slime (3). Rows from
733 on, except the magma 739, are fog volumes and count as air. `mop::LiquidOf` holds the two lists, read from the 5.4.8
table; an id in neither counts as air as well.

The rules are those of the 3.3.5a build:

- the fog comes from the place's two underwater lights, clear and storm, mixed by the weather as in the air; layers they
  leave out come from the map's own water; buildings change nothing
- density, brightness and the sun's share follow `UnderwaterDensity`, `UnderwaterBrightness` and `UnderwaterSun`;
  `UnderwaterMedium=0` draws the air's fog under water instead
- no drifting banks or patches; the mean of the noise stands in
- a ray that rises stops at the surface, at the surface's height divided by the ray's rise
- no fog at all in lava or slime, nor in water without fog data

Calculated on 30 December 2026 from `data/fogdata.bin` for mid-afternoon, share of the scene hidden on a level view in clear weather.
Mulgore's light has only one of the three layers, and what the map's water adds to it is not counted here:

| Light | 10 yd | 25 yd | 50 yd | 100 yd | 300 yd |
|---|---|---|---|---|---|
| Elwynn, 16849 | .15 | .34 | .57 | .83 | 1.00 |
| Mulgore, 201 | .09 | .22 | .39 | .63 | .95 |

One thing differs from the 3.3.5a build: the allowance for the client's glow stays, because the client still draws it there.

**The client's blur under water.** With the camera in any liquid, `0x7B1769` raises the blur's share to at least `0x54` of 255, a third.
`0xD04380` writes that byte into the three colours of two passes of the glow effect at `0x14A13A0`, at 8 of each: the third of the list
at `0x18`, `FFXGlow`, and the one at `0x30`, `FFXGlowWave`, which replaces it under water and lets the picture waver. Both shaders
were read from the client's files: `lerp(picture, quarter-size picture, c.z) + quarter-size picture^2 * c.w`, where `c` is that colour.
The passes read it as they draw (`0xD0770A`, `0xD07C59`), and the effects are drawn after the whole world (`0x7B4A2C` after `0x7B4A22`).

`src/mop/underwater_blur.cpp` sets the three colours to 0 after our fog has been drawn in water, at the start of the glow step, and only
while they hold the client's `0x54`, so the stronger blur of a drunk character stays. The glow's byte beside them is untouched, and so are
the wavering and the client's effect in slot 0 (`FFXUnderWaterLow`, `FFXUnderWaterHigh`), which has light patterns but no blur. The client
writes the colours anew in every frame, so nothing has to be put back. `UnderwaterBlur=1` or the switch in the panel keeps the blur; it
also stays where our fog does not draw, in lava and slime and with `UnderwaterMedium=0`. On leaving the water the log has the number of
frames.

**Seen in the game, 2 January 2027, 01:02 to 01:04**, in Crystal Lake. The owner flipped the switch seven times and sent a picture of
each state: without the blur the water plants and the robe have clean edges, with it they are soft, and colour and brightness look the
same. The log had no error. The camera was still in the water when the log was read, so the count of frames has not been seen.

**Seen in the game, 30 December 2026**, in the lake east of Goldshire, in real rain. The camera was in liquid 5, down to
12.4 yards under the surface, and the logged opacities were the calculated ones for Elwynn at 10, 25, 50 and 100 yards.
At 5.7 yards the mean of the picture went from 30.7 47.9 30.1 to 45.7 96.8 117.7 of 255. The pass cost 1.2 to 1.3 ms there,
against 3.5 to 4.7 ms in the storm fog above the water. The client's own camera agreed in all 12475 frames compared.
The same run was the first with the client's own storm: it read .45 on entering the world and 1.00 ten seconds later.

**The light bends into the water.** On 31 December 2026 at 17:30 server time, in the storm, the owner saw the same lake almost white
towards the sun; the mean of the picture went from 28 43 29 to 147 218 237. Elwynn's fog under water has the same light at every hour and
in the storm, so only the height of the sun changes it, and a level view then looked straight into a low sun. Two rules were added, for
the fog under water alone:

- the light's direction is bent by 1.333 at the surface, and the share a surface reflects at that angle is lost (Schlick, .02)
- a storm turns the light to come from straight above, as from a cloudy sky

Calculated for thick water in Elwynn, looking level towards the sun, at the owner's 1.5 and 1.5:

| Server time | Before | Clear | Storm |
|---|---|---|---|
| 08:00, 16:00 | 150 235 252 | 104 179 215 | 69 142 177 |
| 12:00 | 80 156 188 | 76 152 184 | 69 145 177 |
| 17:30 | 222 255 255 | 100 174 211 | 69 141 177 |

The log of the next dive, the same day at 17:36 in the same storm and also .3 yards under the surface, has the mean of the picture at 57 115 141.
The owner saw this storm view on 31 December 2026 and approved it. Clear weather with a low sun has not been seen.

## The water's surface

The addresses and inputs are read from the program file and from the shaders in the client's archives; the first run in the game
confirmed them.

**Where it is drawn.** `0xDF8F70` draws the liquids, from two queues at `0x166F128` and `0x166F130`; the world calls it from
`0xA0C960`, `0xA0CA2B` and `0xA0CFE0`. Lava and slime have shaders of their own. The water's are loaded at `0x574710` by the water detail
(`0x567320`) and kept as

| Kept at | Shader | Variants |
|---|---|---|
| `0x136AA08` | vertex, `ProcWater` | 12 |
| `0x136AA00` | pixel, `ProcWaterAbove` | 18 |
| `0x136A9F8` | pixel, `ProcWaterBelow`, with the camera under water | 27 |
| `0x136A9F0` | pixel, `ProcWaterAboveFog` | 3 |

With a lower detail `MediumWater`, `MediumWaterBelow` and `Water` take their places. A loaded shader has its variants at `0x60`, `0x38`
bytes each, and their number at `0x58`. A variant's first field is the Direct3D shader.

**How a draw is recognised.** The graphics device is at `0x1298218`, its states at `0x27F8` in it, `0x18` bytes each, and state `0x51` is
the pixel shader. `0x130D70` hands it to `PSSetShader`, slot 9, which the runtime does not rewrite. `mop::WaterShaderInUse` compares
the state's address with the ranges above, which also gives the variant. Just before a draw the client writes all changed states
(`0x133DC0`) and then calls `IASetPrimitiveTopology`, so the survey reads the finished state there.

**What the shaders are given**, from `ProcWaterAbove` for `ps_5_0`:

| Input | What it is |
|---|---|
| texture 0 | the scene under the water |
| texture 1 | a sky or blurred scene, for reflections of no detail |
| texture 2 | the water's colour by depth |
| texture 3 | the mirrored scene |
| textures 4 and 8 | the client's ripples |
| texture 5 | the waves' slopes |
| texture 6 | the ground's distance along the view |
| texture 7 | foam |
| `TEXCOORD4`, `TEXCOORD5` | the place from the camera in yards, the surface's normal |
| `TEXCOORD6` | the place on the screen before division |
| constants 0, 1, 3, 4 | fog colour, direction to the light, its colour, the glint's colour and sharpness |
| constants 5 to 8 | the view matrix, whose third column gives the distance along the view |
| constants 13 to 16 | from the place to the screen |
| constant 26 | from the screen to the textures' coordinates |

So the port does not draw a full-screen pass over the water, as the 3.3.5a build must. It puts a shader of its own in place of the
client's, while the client draws. The vertex shader has three output layouts, which differ only in the fog, one ripple input and the colour;
`WaterVertex` in `mp_water_client.hlsli` holds the part they share, and its registers were compared with all 12 variants.

`water_surface` counts the draws. Ctrl+F12 goes from our water to the client's, to a test and back; the test paints the water by depth: yellow to 2 yards, green to 8, light blue to 25 and dark blue
beyond, with a line at each yard; from below the colours are reddish, and `ProcWaterAboveFog` is violet. `water_survey` logs the
targets, blending, textures and constants of each variant at most three times.

**The first run**, 31 December, Kezan and Stormwind. The client's water was found in all 1800 of 1800 frames wherever water stood in
view, and the hook held. The test view covered the water alone and its bands follow the shore. Seen were `ProcWaterAbove` 13 and 15,
`ProcWaterBelow` 6 and 7 and `ProcWaterAboveFog` 2, the last always together with `ProcWaterAbove` 15 and drawn before it.

| Read before the draw | Value |
|---|---|
| target | the back buffer, 2384 by 1490 |
| blending | source alpha over one minus source alpha |
| depth | tested with less or equal, **not written** |
| stencil | off |
| textures 0, 1 and 6 | the size of the screen; texture 6 is `R32_FLOAT` |
| texture 2 | 8 by 64 |
| texture 3 | 512 by 512 |
| textures 4 and 8 | 1024 by 1024 |
| texture 5 | 512 by 512 with 10 levels |
| texture 7 | 256 by 256, BC1 |

**The water's depth.** As the client does not write it, the fog reached through the water to what lies behind. Off Kezan the sea floor
ends, so the fog took the far sea for open sky and covered it, almost black at night, and only where the oil rig stands
behind the water did the sea show, in the rig's shape. `water_depth` keeps a depth of its own: before the first `ProcWaterAbove` draw
of a frame it copies the scene's depth, binds the copy in the client's place with writing switched on, and puts the client's target and
state back before anything else is drawn. The fog's pass then draws the scene's depth into that copy wherever it is nearer, and the
fog, the shafts and the light's shadow read the result. The client's own depth is never changed, for `ProcWaterAboveFog`,
wakes and ripples lie in the same plane and would be tested against it. Water seen from below is left out, as the fog there already
ends at the surface's height. Confirmed in Kezan on 31 December: the sea runs to the horizon, the rig has a plain reflection, and the
depth was kept and used in every frame with water, none refused.

**The kind of water.** `0x575480` sets the draw up. It copies numbers of the `LiquidType` row into the pixel shader's constants,
through `0x56E830`, which reads the row's number `n` at `0x31C + 4n` of the liquid object: 13, 14, 15 and 6 into constant 23 and 12,
11, 9 and 10 into constant 27. The third value of constant 23, the strength of the ripples, tells the kind: 2 for every ocean, 2.5 for
lakes and rivers of the ground, 1 for water of buildings, and indoor water (row 17) also has 1 as the fourth. `0x574D50` picks the
variant: twice the reflection's kind, plus 6 for each ripple window, plus 1. With two windows, 13 mirrors and has the coarse scene, 15
has the coarse scene alone and 17 the mirror alone. So the variant says nothing of the kind of water.

**Our water.** `mp_water_surface.hlsl` takes the place of the variants 12 to 17, those of Liquid Detail at Ultra with ripples; its input
registers were compared with the client's four pixel shaders and with the vertex variants 8 to 11 that feed them. It keeps the
client's ripples and reflected scenes, and kept its foam until ours came (below). New are

- the colour and clearness: each channel is absorbed by itself over the yards of water behind the surface, and sun and sky scatter in
  it, as in `vw_optics.hlsli`, with the numbers of the 17 types in `waterdata.bin`
- the type: from `watertypes.bin` by map chunk, spread two chunks outwards and blended between chunks. Seas and indoor water have one
  type each; a chunk without a type, and every map but the two old continents, has the general lake
- the light: the drawn sun or moon with the direct light, and the mean of the sky's five colours
- the reflection's share by the angle of view, and a glint under the drawn sun or moon that a storm hides

**The surface from below.** The client's own is very dark: with the camera under water it draws `ProcWaterBelow` with the zone's
colour over the scene above. The owner asked for the 3.3.5a one. `mp_water_underside.hlsl` takes the place of the variants 6, 7 and 8 of
each of the three groups of nine, those with both ripple windows; their code is the same in all nine. Its rules are those of
`SurfaceFromBelow` in `vw_underwater.hlsl`:

- the surface mirrors the water's own light below it, shaded down to a quarter at grazing angles, in full from a cosine of .5
- the waves count with 40% of their slope; the client's ripples are added, which 3.3.5a leaves out, so rings of rain show from below
- what lies less than 3 yards past the surface keeps its own picture, and the mirror takes over within the next yard

The light of deep water is not marched for each pixel as in 3.3.5a. `ResolveWaterGlow` works out each layer's share of a level view with no
end, 64 steps, once a frame with the camera under water, and the shader adds the phase of the mirrored direction. The fog drawn later
adds the water up to the surface. With no fog data for the water, the simple fog or the fog off, the client's surface stays, and
Ctrl+F12 goes to it as well.

The waves and ripples of both surfaces are in `mp_water_rippling.hlsli`. The three shaders from above have the same instructions as before the
move. Calculated for Elwynn at 17:30 in a storm, 5 yards deep, in 0 to 255:

| Degrees up | 2 | 5 | 10 | 20 | 30 | 60 |
|---|---|---|---|---|---|---|
| Surface with the water before it | 67 137 172 | 61 123 154 | 58 118 148 | 63 130 164 | 66 138 174 | 72 144 180 |

Level water has 69 141 177 there.

**Its first run**, 31 December 2026, Crystal Lake at 17:51 server time in the storm, down to 14.2 yards deep. The log had our surface in
every frame with the camera under water, always variant 6, with no warnings and no lasting jumps. With the surface in view the picture after
the fog had means of about 57 117 147. The fog took .47 to .83 ms under water and the waves .30 ms. The owner approved it.

**Its first run**, 31 December, Crystal Lake in Elwynn at 09:06 server time. The log had our water in every frame it was chosen, type
1324, its own depth in every frame, and no error. The fog cost 2.6 to 2.7 ms with our water and with the client's. The owner called
the look good. Sea, swamp, canal and night have not been seen.

**Its waves.** `water_waves` makes the 3.3.5a build's waves in three compute shaders, all in `mp_water_waves.hlsl`: the spectrum at this
moment with the transform along the rows, the transform along the columns, and the slopes, their squares and the two foam states
with it. The random numbers and strengths come from `water_spectrum.cpp`, shared with the 3.3.5a build, at the start. A pattern is 256 by
256; there are ten, in the layers of one texture (17) and one for the foam states (18), read with the client's own wave sampler (5).
Compute shaders have bindings of their own, so the client's drawing state stays as it is. The waves are made before the first water
draw of a frame, and only the patterns of the lake, the sea, indoor water and the types within 24 chunks of the camera.

A Python model with the shader's own indexing agrees with the plain Fourier sum to 1e-17. It gives these slopes, as root mean
square, at `WaterWind` 1 and time 100 s:

| Pattern | Yards | Slope | Used by |
|---|---|---|---|
| 0, 1, 2 | 32, 64, 16 | .012, .045, .010 | lakes and rivers, indoors 0 and 1 |
| 3, 4, 5, 6 | 128, 256, 512, 32 | .035, .022, .004, .059 | the sea |
| 7, 8, 9 | 32, 32, 46 | .019, .105, .025 | some zones' own types |

The bubbles in the water that brighten it are 0 there, except .048 in pattern 9. From the waves come the refraction, the scattering in the
crests, the roughness of the reflection and the glint, as in `vw_optics.hlsli`. The glint has the sun disc's colour with the brightness of
the direct light. `WaterWaves`, `WaterWind`, `WaterReflectionWaviness`, `WaterSpecular`, `WaterMoonGlint` and `WaterGlintWidth` have the 3.3.5a
settings' meaning.

**The waves' first run**, 31 December, a river on the Wandering Isle. Seven patterns cost .38 to .47 ms of the graphics card, and no error
was logged. Over 21 seconds each at one place, 1800 frames took 20.8 s with our water in 1692 of them and 21.0 s with the client's
alone, so both ran at about 86 frames a second.

**The zones' own colours.** On that river the client's water is green, 107 129 76 on the screen, and ours was brown, 129 109 74. The
isle's river colours are 0 58 6 near and 29 86 51 far, but the general lake scatters only a quarter of the light, so the river bed and the
orange reflection decided the colour. White light and the zone's colour in full changed the calculated result by at most 19 of 255.
The client takes the colour as it is, from texture 2 by depth times the vertex light, and gives the reflection 60% of it. Our
water now scatters that colour, unchanged by the light, and gives half of it to the reflection. `WaterZoneColors` is the share, 1 by
default; at 0 the colours are those of Forever's types. Calculated for the isle from 82 97 60 to 96 111 74 at 5 and 12 yards without that half, and
71 93 55 to 86 102 64 at 5 yards with it, before the fog.

Its first run, 31 December, was on maps without types alone: the same river was green, with the waves and the glint on it. 1800 frames
took 12.5 to 13.0 s with our water and 13.2 to 13.7 s with the client's. The owner asked for it on every map, so it now holds for the old
continents and indoor water too, where the type still decides clearness, waves and reflection. Seen in the game on 31 December 2026 in
Crystal Lake at 13:56 and approved by the owner; the log has it on Kalimdor in zone 6452 too, with .33 to .55 ms for the waves.

**Variants 16 and 17** first appeared there. They are 12 and 13 without the coarse scene of texture 1, with the fog colour of constant 21 in
its place; their inputs are the same. The port replaces them as well.

**The foam.** `water_foam` and `mp_water_foam.hlsli` draw the 3.3.5a build's three foams in place of the client's strip along the shore:
one by the depth under the water, one by the way the eye goes through it, and one on the wave crests. Its rules are those of `FoamAlbedo`
and `FoamLight`. The 14 patterns of `waterdata.bin` lie in one array of 1024 by 1024 (19), the smaller ones enlarged, and the four with
colours of their own also in one of 512 by 512 (20); both are read with sampler 5. Where chunks of different types meet, each type's foam
counts by its share. Foam covers what lies under the water and makes the reflection and the glint rough. The light on it is the client's
ambient and direct light, or the vertex light in a room.

As the client's strip is gone, 12 and 13 share one shader, and so do 14 and 15, and 16 and 17. All variants now have foam.

`WaterFoam` is the strength at sea, .8 by default, and `WaterRiverFoam` the one everywhere else, 1. Calculated share of the surface under
foam, looking down at 30 degrees:

| Yards along the view | Lake (1240, 1324) | Sea (1250) at .8 |
|---|---|---|
| .1 | .36 | .22 |
| .25 | .19 | .17 |
| .5 | .02 | .14 |
| 2 | 0 | .12 |
| 4 | 0 | .07 |
| 8 | 0 | .01 |

So a lake has a rim of less than half a yard and the sea lace over its first six yards or so. The crests' foam state is near 0 at
`WaterWind` 1 for almost every pattern, so little of that foam is expected.

**The foam's first run**, 31 December 2026, Kezan's sea at 13:15 and Crystal Lake in the rain at 13:20 server time. No error; the waves
cost .30 to .38 ms. The owner accepted the sea and found the lake's edge too hard. On the picture the red channel went from 60 to 90
within some 15 pixels on the land side and back over 50 on the water side, as the lake's foam is strongest at the waterline and gone
within half a yard.

**Softer lakes and rivers.** `WaterShoreSoftness`, 1 by default, applies to everything but the sea, which constant 23 marks with 2
(Kezan had 1 1 2 .7). At softness s the foam starts from nothing over .6 s yards of depth, its reach is 1 + 3 s times as long and its
strength is divided by 1 + s; the water itself fades in along a smooth curve over .5 (1 + s) yards. Calculated steepest rise of the
foam's cover, a yard of depth, and its peak:

| View down by | Softness 0 | Softness 1 | Softness 2 |
|---|---|---|---|
| 17 degrees | 2.63, .114 | .36, .059 | .12, .032 |
| 30 degrees | 1.62, .100 | .38, .090 | .14, .053 |
| 60 degrees | .94, .081 | .28, .091 | .12, .068 |

At 0 lakes and rivers look as in the first run. Seen on 31 December 2026 at 13:28 server time at the same place, and approved by the owner.

**The rivers' flow.** `water_current` and `mp_water_current.hlsli` read `waterflow.bin` as the 3.3.5a build does: the camera's map tile and its
eight neighbours lie in one map (21), the waves are taken from two places that move against the current, half a second apart, and grow
rougher with its speed. The foam of the rapids comes in above a speed of .05. `WaterFlow` is the strength, 0 to 2, 1 by default. Water
in rooms and beyond 533 yards does not flow. The old file covers the two old continents only; the newer zones follow below.

The file was made for the old world, so it was compared with the water in this client's own map files:

- Of 3491 map chunks that flow, 3112 have water here. Of the other 379, 104 have no water beside them either; nothing is drawn there.
- Following the drift for up to 400 yards from the middle of a chunk, the water's level falls by more than .3 yards in 342 cases, rises in 6
  and stays level in 734. So the rivers run downstream.

Fast water near Crystal Lake is in the river north of it, at 48.6 58.1 and 49.5 50.9 of Elwynn, with a speed of .24 to .27 and nearly the
whole foam of the rapids. Seen there on 31 December 2026 at 13:33 server time: foam streaks along the river, the lake calm beside it. The
log had speeds of .039 and .061 at the camera, no error, and the waves at .33 to .36 ms as before. The owner called it correct.

**Ripples of units.** With Liquid Detail at Ultra the client already simulates ripples as the 3.3.5a build does. Its shader
`PropagateDisplMap` computes `.97 * edge * (half the sum of the four neighbours - the height before)`, which is the 3.3.5a step.
What differs is how a unit disturbs the water. The client adds a pulse with a period of 800 ms while the unit moves, so it sends out
ring after ring; the 3.3.5a build holds the water down along the unit's path, which leaves a thin V and one ring at each start and stop.

`0x56B680` runs the simulation once a frame from `0x9D0539`, in this order for each window:

1. discs and shapes that pass, drawn once and then cleared (`0x569A40`); rain adds its drops here through `0x5691E0`
2. for each step due, two at most: the units' discs, the shapes of boats, and then the spreading (`0x56B260`)

| Kept at | What |
|---|---|
| `0x136953C` | number of windows, 2 at Ultra |
| `0x13694B8` | the picture written last, turned over before each spreading; 0 or 1 for the first window, 2 or 3 for the second |
| `0x13694C0`, `0x13694C8` | a step in ms (25, 50) and the points a side (1024) |
| `0x13694D0`, `0x13694D8` | the share of a step passed since the last one, and the time of that one |
| `0x1369648`, `0x1369660` | the corner of each window, `0xC` bytes, and its size in yards, 8 bytes: 102.4 and 512 |
| `0x13696D0`, `0x1369710` | the passing discs and the units' discs, one list of `0x20` bytes for each window: count, then the entries at 8 |
| `0x13695A0`, `0x13695B0` | pixel shaders that spread the ripples and draw the discs |

A disc is the place, the radius at `0xC`, the strength at `0x10` and the period at `0x14`. `0x66FF40` writes a unit's disc: the radius is a
tenth of the model's plus .2, and the strength is the sine of the share of its body under water, times half of one plus a sixth of its
speed. It is 0 while the unit stands still or is out of the water. The splash and wake pictures are drawn only without the second
window, so nothing has to be hidden here.

`ripple_step` leaves the simulation to the client and takes over two of its draws. The spreading gets `mp_ripple_step.hlsl`, the same
step followed by the 3.3.5a footprints, read from the units' discs. The client's draw of those discs gets a shader that discards
everything. Discs that pass are recognised by their list not being empty yet, so drops of rain stay, and so do boats. The window being drawn
is the one whose picture has just turned over. The numbers are fitted to the 3.3.5a look:

- the level is `4.5 * WaterRipples`, 2.25 by default instead of 3, for the client's shorter distance between points (.1 yd) and its
  stronger shading (constants 23 and 28, 2.5 for lakes); the damping is .9774 for the shorter step
- the radius is .34 of the model's, .3 to 6 yards; a unit of the second window is taken into the first while it is inside it
- the path is cut at the time of each step, so its pieces are 24 to 26 ms long at 60 frames a second instead of 15 to 35
- a unit that falls faster than 5 yd/s within .25 s of touching the water sends out one splash, at most every 2 s

In a calculated run at 7 yd/s, the mean slope 2 to 5 yards behind the unit is .385, against .376 in the 3.3.5a build and .619 with the
client's pulses; standing still, it is below .002 beyond 1.5 yards in both. `WaterRipples` is the strength, 0 to 2, .5 by default. Ctrl+F12 compares
with the client's ripples, together with its water.

**Its first run**, 31 December 2026 at 17:10 server time, Crystal Lake in the rain. The log had 306 to 497 near steps in 1800 frames, one
of them left to the client, up to two units at once, 10 splashes, and .04 ms a step. The owner missed the rings of the rain.

**Rings of rain.** `0x9D3980` drops them, after the weather's update. While the weather is rain and stronger than .2, every 33 ms brings 20
drops within 50 yards of the place at `0x1F0` of the weather. A drop has a radius of .3 yards and a strength of -.2 to -.4, times 1.25 in
the near window (`0xEE6CE8`). They only go to the first window. In a calculated run the steepest slope of a ring is .28 to .30 after
100 ms, .13 after 400 ms and .1 after 600 ms, about the same with both dampings. Seen 25 degrees from above, a slope of .13
changes our water by about 6 of 255, before the fog. So the drops are now drawn by `mp_ripple_drops.hlsl`, the client's shader times
`WaterRainRings`, 2.5 by default; the same slope then gives about 22. Every 1800 frames the log has the number of drops the client sent,
which had not been measured before. Seen on 31 December 2026 at 17:30 server time and confirmed by the owner; the log had
3560 to 6820 drops in 1800 frames, 20 in each draw.

**Water types of the newer zones.** `tools/mop/convert_new_waters.py` reads the inland water of the client's own map files and writes
`data/watertypes-5.4.8.bin`, installed as `watertypes.bin`: the 10890 chunks of the old file, unchanged, and 7391 more.

```
python tools/mop/convert_new_waters.py <client>/Data data/watertypes.bin data/watertypes-5.4.8.bin
```

There is no authored type for these zones. The choice rests on two things: how the old file treats such places (1325 for large lakes,
1288 for rivers, 1319 for Ashenvale's clear water, 1337 for Feralas, 1297 for the swamps), and the client's opacity of deep water in
`LightParams`, field 6. That is 1 in nearly all of the old world, but .4 to .7 in the clear zones below; no newer zone is set up as a swamp.

| Zones | Lakes | Rivers | Other water |
|---|---|---|---|
| Jade Forest, Kun-Lai Summit, Vale of Eternal Blossoms, Dread Wastes, Timeless Isle, Isle of Giants, Hyjal | 1343 | 1319 | 1319 |
| Uldum, Twilight Highlands, Gilneas, Lost Isles, Kezan, Krasarang, Valley of the Four Winds, Townlong, Isle of Thunder | 1325 | 1288 | 1240 |
| Wandering Isle, clear in the client too, but its river was approved with the general lake | 1325 | 1240 | 1240 |

Lakes and rivers are told by the name of their area. The rest of Feralas has 1337 and that of Un'Goro 1297 now. Deepholm's quicksilver, the
sea and dungeons are left out. Every new chunk outside the Isle of Thunder, 7086, was checked against its place in the world and has
inland water there. Calculated for the Jade Forest at 6 yards, 59% of the light comes through instead of 40%. Seen on the Wandering Isle on 31 December
2026 at 14:02 server time, in the pool at 1213 3511, and approved by the owner, who missed the flow in the rivers there.

**Flow of the newer zones' rivers.** `tools/mop/build_river_flow.py` writes `data/waterflow-5.4.8.bin`, installed as `waterflow.bin`: the
4419 blocks of the old file, unchanged, and 4784 more. It takes about 50 seconds.

```
python tools/mop/build_river_flow.py <client>/Data data/waterflow.bin data/waterflow-5.4.8.bin
```

The client has no authored flow: `LiquidObject.dbc` has fields for direction and speed, but they are 0 in all rows but one. So the
current is calculated from the water in the map files, on cells of 4.17 yards:

- Cells whose levels differ by less than 1.5 yards belong to one body, and level bodies up to 3 cells apart are joined.
- A body empties where lower water or the sea lies within 8 cells, and is fed where higher water does. With only an outlet, the source is
  the far end; with only an inlet, the water spreads over the body; with neither, it runs from its highest to its lowest cells, or stays
  still if they differ by less than .3 yards.
- Between the two a potential flow is solved, so a narrow river runs fast and a wide lake hardly moves. The slope adds to the speed.

These currents are derived, not authored, and may differ from what an artist would have drawn. A separate script read the finished file and
followed the drift for up to 450 yards:

| Map | Falls | Level | Rises | Median speed | 99% |
|---|---|---|---|---|---|
| Eastern Kingdoms, newer zones | 551 | 617 | 0 | .017 | .189 |
| Kalimdor, newer zones | 845 | 905 | 4 | .022 | .188 |
| Lost Isles and Kezan | 266 | 259 | 0 | .045 | .137 |
| Gilneas | 157 | 309 | 0 | .017 | .088 |
| Wandering Isle | 919 | 619 | 1 | .037 | .159 |
| Pandaria | 4855 | 3143 | 258 | .035 | .172 |
| Isle of Thunder | 172 | 102 | 0 | .064 | .178 |

Most of Pandaria's rises, 218, are in the Gilded Fan and the Gilding Stream. The client's water has a hump of .8 yards there, but the river
as a whole runs from the lake at 145.4 to its fall at 144.8. Closed ponds stay still, the pool at 1213 3511 among them.

Seen on 31 December 2026 at 14:25 server time on the river south of Wu-Song Village, at 1330 3700, and approved by the owner. The log had
245 tiles loaded, a speed of .020 at the camera, no error, and the waves at .32 to .44 ms.

## Grass

The client's name for its grass is detail doodad. Everything here is read from the program file and the shaders in the archives.

| Kept at | Shader | Variants |
|---|---|---|
| `0x157D4F8` | vertex, `DetailDoodad` | 16 |
| `0x157D4F0` | pixel, `DetailDoodad` | 32 |
| `0x157D508` | vertex, `PrepassDetailDoodad`, for the depth alone | 4 |

The vertex shader is state `0x4D` of the graphics device. `0x130AEF` hands it to `VSSetShader`, slot 11. A variant's number is made of
bits: 1 with instancing (`detailDoodadInstancing`), 2 for plants that fade near the place
in constant 28, 4 with shadows, 8 with lamps. The depth shader has the first two.

**The client's own wind.** Constant 24 holds the time and a strength of .06 yards, set each frame at `0x9F2B60`. Every plant moves in a
circle, `cos(time + phase)` and `sin(1.2 time + phase)`, with a phase of its own. A corner's weight is its height in the model times 2/3,
at most 1, times the factor of `GroundEffectDoodad.dbc`. That factor is 1 for 900 of the 916 rows, stones included, but `0x9F4FD0` sets
the weight to 0 for a model that is lower than half a yard throughout. No stone in the table is that tall. The few solid things that are:
three bones of the Eastern Plaguelands, one of Desolace, the ores `dh_ore` and some mushrooms.

**Our wind.** `grass_sway` puts `mp_grass.hlsl` in place of all 20 vertex shaders, while the client draws. The wind is the one of the
3.3.5a build: waves of 18 and 6.5 yards run over the field at 3 and 4.1 yards a second, with a lean of .35, and the plants part around the
character within 2 yards. What differs:

- The weight is the client's, so the survey of the blades is not needed. A plant a yard high moves as far as in 3.3.5a, a lower one less.
- The plant's own phase takes the place of the hash of its position.
- A corner that is moved aside also sinks, so that a parted plant is not stretched.
- The camera is taken from the view matrix in the client's constants, and the character's place is given relative to it.

`GrassWind`, `GrassWindStrength` (0 to 5, 2 by default) and `GrassParting` set it; Ctrl+F4 goes to the client's grass and back. Our
constants are in slot 13 of the vertex shader.

**Checks without the game.** The inputs and outputs of the 20 shaders equal the client's in name, number and register. A Python program
ran the compiled code of the client's and of ours on 150 random plants for each variant, without wind: the largest difference was
1.1e-16. Changing each constant alone changed both alike, except the fourth number of constant 23, which ours leaves out and the client
always sets to 0 (`0x9F5E2C`). The steps that give the position are marked precise and are the same in a drawn variant and its depth
variant. At strength 2 the tip of a yard-high plant moves by .05 yards at the median and .2 at most, at up to .14 yards a second.

**Seen in the game, 31 December 2026**, near Goldshire in Elwynn at 14:55 server time, and approved by the owner. The client used the
instanced shaders with shadows, drawn variant 5 and depth variant 1, once a frame each. Both were replaced in every frame while our wind
was on. The hook on slot 11 was set once and never had to be renewed, and the log had no error.

## Lamps

The client keeps its lamps as 3.3.5a does, found from the name `M2Light.cpp`. `0x171C20` registers a light: it hangs a
point light in a table of 32 by 32 cells of the world, each a list, and any other light in one list of its own. On
3.3.5a the table has 64 by 64 cells.

| Offset in a light | Holds | Evidence |
|---|---|---|
| `0x00` | its model scene | `0x171C33` |
| `0x08` | stamp of the frame its model was last drawn in | `0x185DFF`, from the scene's `0x68` |
| `0x0C` | type, 1 for a point light | `0x171C3F` |
| `0x10` | position in the world | set by `0x171FF0`, handed out by `0x171E40` |
| `0x40` | colour | handed out by `0x171E40`, uploaded unchanged by `0x172130` |
| `0x58` | falloff: constant, linear, quadratic | the same two; `0x171F10` starts them at 0, .7 and .03 |
| `0x64` | on or off | `0x1720D0`, which also takes the light in and out of the table |
| `0x68`, `0x70` | the link that leads to it, the next light | `0x171D1E` to `0x171D37` |

The table hangs at `0x80` of the scene. The world's scene is at `0x30` of the object `0x1573150` points to;
`0x9B8880` returns just that. The light query `0x1733C0` switches off a light whose stamp is old (`0x173581`), so a lamp
leaves the table once its model is no longer drawn. The 3.3.5a build can keep such lamps (`LightStay`); this port does not.

`mop::GatherLamps` walks the table each frame, checks every link both ways, and hands the lamps to the original's own
code, `engine_lights` and `local_light_stabiliser`, which ranks them, merges twins, keeps eight and fades changes over
a second. To compile for 64 bits, the 3.3.5a light's three pointers are now declared as the 32-bit numbers they are.

The first shader differed from the original's; the present one is under "The table" below. The march stored the fog's density at each of its steps, seen through the fog before
it, and each lamp then took six samples along its stretch of the ray: four before the point nearest to the lamp and
two behind it, spaced by the inverse hyperbolic sine, which suits a light that falls off with distance. Calculated on
30 December 2026 for 400 random views against 6000 samples, in steps of 255 on the screen: .04 in the middle case,
.75 at the 95th percentile, 1.9 at worst, in fog from .0005 to .016 per yard. Eight samples spaced by angle gave 3.0 and 7.7.

A model's lamps lie in one packed block with its other lists, directly after one of 12 byte entries (`0x195CCF` to
`0x195DA7`), so a lamp's address is a multiple of 4 and not always of 8, unlike the scene's and the table's.

Lamps do not glow under water or in the simple fog. Without a lamp in view the shader without lamps draws.

**First run, 30 December 2026, around Goldshire.** The check on each address asked for a multiple of 8. It refused the
table at the first lamp in five spells, and only one lamp was ever shown: one that moved, with a plausible place, colour and the usual
falloff. The user saw no difference with Ctrl+F8. The check now asks for a multiple of 4.

**Second run, the same day, Goldshire and the Forsaken starting zone.** No address was refused, the table held no lamp in
Goldshire, and the user again saw no difference. The key worked; there was nothing for it to switch.

**The lamp models carry no light.** Read from the client's archives: 24 `LAMPPOST.M2`, `GENERALLANTERN01`, its `02` and
`STORMWIND_STREETLAMP_02` stand around Goldshire, all without a light; only `STORMWINDGYPSYWAGON01` has one. The stock 3.3.5a lamp
post has none either. The lamps that glow in the owner's 3.3.5a client get their lights from the models of its Project
Reforged pack (`patch-D.mpq`, 224 lit models). Its lamp post is 1, .55, .2 at intensity 1.5, which is the
2.1, .5637, .0609 in that client's log.

So `tools/mop/build_lamps.py` writes `lampdata.bin` from both clients: every model and building the 5.4.8 map files place,
with the point lights of the 3.3.5a model of the same name. A model with a point light of its own in 5.4.8 is left out, as the
client's table has it. The file holds the place, the colour in gamma space and one flag; the falloff is 0, .7, .03 for
all, as the 3.3.5a log shows. On 30 December 2026: 47687 lamps on 156 maps, in 30 seconds, without a problem. The archives'
patches are checked against their MD5 sums.

The file is not in the repository (`.gitignore`), since its light values come from that pack. Build it with

    python tools/mop/build_lamps.py <5.4.8 Data> <3.3.5a Data> data/lampdata.bin

and put it in the client's `Data\Luxvelum`.

**Lamps that 3.3.5a does not know.** The 5.4.8 maps place 5750 models that no 3.3.5a archive holds. Those with a lamp's name
and a flame or glow of their own get one light, worked out by `tools/mop/model_glow.py`:

- place: the flame particles, else the glow particles, else the additive flame or glow surfaces, at their mean
- strength and warm colour: the pack's usual values for a fire, a lamp post, a lantern or a candle
- any other colour, such as the blue fires of the Mogu or the violet lamps of the Twilight's Hammer: that of the
  particles' or surfaces' tint and texture, with no channel under .35 of the strongest

Tried on the lamps that the 3.3.5a pack lights by hand, 127 models: the place is .11 yards off in the median and .36 at the 90th
percentile; the strength is the same in the median; a colour channel is .15 off in the median, and blue or violet fires drawn
with orange textures can come out orange. A lamp that is off, broken or without a glow stays dark, as do models that
3.3.5a has without a light. On 31 December 2026: 26526 more lamps of 180 models, none of the 47687 before them changed,
74213 on 188 maps, among them 4804 more on Pandaria's mainland, 1752 in the Eastern Kingdoms, 1061 in Kalimdor and 681 in
Gilneas. The densest spot has no more lamps than before. Not yet seen in the game.

A placed model turns by `Ry(b - 270) Rz(-a) Rx(c - 90)` for its three angles a, b, c. Checked on a screenshot with the camera
from the log: of two lamps in view, the one 99 yards away falls on its lantern and the one 21 yards away about a foot
beside it, with 1.5 seconds between the log's camera and the picture.

**Rooms.** 3.3.5a drops the lights of rooms it does not draw; a fixed list does not, and they would glow through the walls.
A lamp is marked as indoors if every building group that lists it lacks the bits `0x48`, the rule of the client's camera
fog query (see Indoors): 22234 of them. Those shine only while the camera is in a room, so a lit room seen from the street does not glow.

**How much to expect.** Calculated with the shader's formula for the lamp post 21 yards away, one yard beside it, red
channel in steps of 255: on daylit grass +5 in Elwynn's clear fog and +32 in fog of .016 per yard; on a dark background
+14 and +55. In clear weather by day the glow can hardly be seen.

**Third run, the same day, Goldshire, its inn and the Forsaken starting zone.** The user saw the glow work. In all 47
reports eight lamps glowed, of 14 to 24 in view; the client's own table gave at most two. In the inn the room's lamps
joined, 43 to 45 within 300 yards against 28 to 31 outside. No capture was refused or held; three lamps gave way to
stronger ones and faded out.

The lamps cost much. Fog in milliseconds of the graphics card at 2384x1490, from the reports each press of Ctrl+F8 closes:

| Place | Without lamps | With eight |
|---|---|---|
| Goldshire, clear | 1.7 to 1.9 | 4.0 |
| Goldshire, storm key | 4.3 to 4.7 | 6.9 to 7.9 |
| the inn, storm key | 4.5 to 4.8 | 8.0 to 8.6 |

**The table.** The compiled shader held seven copies of the march's 32 stored values, in indexed registers, and moved
all of them whenever they were handed to a function. The march now keeps eight values in two plain registers, spread over
the steps up to 423 yards. For the lamps themselves `mop::CreateLampTable` sums a lamp's light along a line once: falloff 0, .7, .03
times the phase, 257 places along the line by 65 distances beside it, both spaced by squares, with the first moment
next to the light. The difference of two reads is a lamp's light between two points of a ray, and the moments give
the place it comes from on average, where the haze is read. The shader went from 806 to 422 instructions; without lamps it has 310.

Calculated against 1500 sums on 1500 random views, 683 of them with a visible glow, in steps of 255: .03 in the middle case, .33 at the 95th
percentile, 2.2 at worst; the six samples give .04, .45 and 2.75 on the same views. Across a lamp the glow falls
without rings. The table has no fade at the edge of a lamp's reach, so the reach is cut to .875 of it. A lamp with
another falloff glows with the usual one, and the log says so once.

Measured in the game the same evening, eight lamps, from quick presses of Ctrl+F8 on one spot, in milliseconds:

| Place | Without lamps | With eight | Cost before the table |
|---|---|---|---|
| Goldshire, clear | 1.6 to 2.0 | 2.0 to 2.2 | about 2.2 |
| Goldshire, storm key | 4.2 to 4.9 | 4.3 to 4.9 | 2.5 to 3.5 |
| the inn, storm key | 3.9 to 4.2 | 3.9 to 4.2 | about 4 |

So the lamps now cost about .25 ms in clear weather and nothing that can be told from the noise in storm fog. The table took
1.1 ms to make, once. The user saw the same glow as before.

**Too bright in thick fog.** In Gilneas City, 31 December 2026, eight street lamps turned the whole view orange: the frame's
mean went from 16 to 137 of 255 in storm fog, and from 14 to 88 without the storm. `CataclysmLocalLights` and `PandariaLocalLights` stood at 4,
a guess from before any lamp glowed there, which over the density of .7 made a gain of 5.71; and the fog has .04 per yard at
the camera in the storm and .015 without, against .0045 in Elwynn's rain and in Stormwind. A sum over that view gives 129, 80, 43 where
the log read 137, 82, 50. Both settings are now 1. The gain is also scaled by .0075 over the fog's density per yard at
the camera wherever that is thicker, so what looked right in the old world stays as it was. Calculated for the red
channel:

| View | Without lamps | Before | Now | Brightest spot now |
|---|---|---|---|---|
| Gilneas City, storm | 26 | 129 | 42 | 71 |
| Gilneas City | 35 | 103 | 51 | 94 |
| Stormwind, four directions | 13 | 31 to 37 | the same | 68 to 82 |

Around most lamps of the newer zones the fog is as thin as in the old world, .001 to .002 per yard by night; the
storm fog of Pandaria has .011 in the median and .026 at the 90th percentile.

## Light shafts

`GodRays` (0 to 8, 0 = off, the default) and Ctrl+F7. The rules are the 3.3.5a build's: a quarter-size picture of the
bright sky around the sun (`mp_ray_mask`), blurred away from the sun twice (`mp_ray_blur`), then only the share of
open sky above the least one found along an arc on either side (`mp_ray_shafts`), so an open sky draws nothing. The
fog's own shader adds the result last, before the dither, with the client's glow step taken into account. Strength
falls with the sun's height, sunless zones, indoors and the sun's distance from the screen; the moon has .35 of the
sun's. Unlike in 3.3.5a, where no such factor was found, it also falls with the storm, as the client hides the sun and
the moon then (see "The sky"). There are none under water. The colour is the hue of the zone's most forward-scattering fog layer.

The source is the scene before the fog, with the player's character in it. The character's pixels are therefore
found and kept apart, for which its position is needed:

| RVA | What |
|---|---|
| `0x157C3C0` | own character's position, three floats, written every frame |
| `0x9BB7B0` | the writer, at `0x9BB89E`, `0x9BB8A7` and `0x9BB8B8`, from its eighth argument (3.3.5a: `0x7831A0`) |
| `0x7B1AB0` | the caller: takes the active player's object and asks its position at `0x7B1B61` (`call [rax+0x138]`) |

Without a player the caller passes zeros; the character then counts as not found once it is over 100 yards away.

The client's own sun shafts (`sunShafts "2"` in the owner's `Config.wtf`) are left as they are and come on top.

First seen in the game on 30 December 2026 in the Wandering Isle (map 860, whose clock stands at 16:00, so the sun is
always up there): the owner reported that the shafts work, with strengths of up to 3.2 in the log. The fog with shafts
took 2.0 to 2.4 ms against 1.4 to 2.0 without. Not yet seen: the moon's shafts, and the outline of the character in
front of the sun, where the 3.3.5a build had a mild fringe while it used the same source.

The owner also saw a round shadow under the character. The region kept apart was an upright cylinder of 3 yards from
half a yard below the feet, as in the 3.3.5a build, so the ground within it got no shafts while the ground around it
did. A pixel now counts as the character only above a cone from the feet: .1 yd plus .6 yd for each yard away, fading
in over .3 yd. Calculated for a plane through the feet, no ground is left out up to 30 degrees, 3% of the disc at 35,
15% at 40 and 28% at 50. On the body the cover starts at .2 to .4 yd above the feet. The ground near the feet also
blocks the sky for the shafts again, as any other ground does. The owner confirmed the shadow gone the same evening.

The shafts also fade out as the sun leaves the screen, from .6 beyond its middle to 1.6 in units of half a screen,
as in the 3.3.5a build. With the sun 31 degrees up they have .4 of their strength at a level camera and none once it
looks 8 degrees down.

The zone fog's shader is built with and without the shafts, as with the lamps: 190 instructions that no pixel needs
while the sun is down.

Times from the evening of 30 December 2026 after 20:47 do not compare with earlier ones: the fog took 3.5 to 4.2 ms in
clear weather and 8.5 in the storm test, with the same 422 instructions that took about 2 and 4.5 before. Another
game had been started on the same graphics card at 20:47 and was still running.

## Things in front of the sun and moon

First night run, 30 December 2026, 22:59, Elwynn before Stormwind's gate: the shafts were there, and the owner found the
moon too bright and shining through buildings and trees. By the log the moon stood at .477 .339 on the screen, behind
the hill in front of the camera, while the hill, the walls and the trunks around that spot were bright. The fog's
scattering followed the light's direction alone. The 3.3.5a build traces the client's own sight line for this and takes
32 depth samples around the light; neither had been carried over.

Here it follows from the depth picture, without a call into the client. A point at forward distance `s`, seen at `p` on
the screen, looks towards the light along the straight line from `p` to the light's place `q`, and at the share `w` of
that line the way lies at distance `s / (1 - w)`. The point is dark if that is behind what the picture shows there while
the point itself is in front of it. Where something nearer than the point hides the way, what was last seen behind it is
taken to go on. `mp_light_shadow` does this with 21 samples a line at a sixth of the size for eight distances, 6.25 to
800 yards, each twice the last, with the light spread over a disc; two blurs of 4 by 4 follow. The march mixes each
layer's phase by it towards the phase 60 degrees from the light, the 3.3.5a build's rule, so the haze keeps its own
colour. It holds for the sun too. A light beside the screen counts as far as the line runs on the screen; none is drawn
under water. `LightShadow=0` or Ctrl+F5 turns it off.

Checked in a Python model with a hill, a gate, trees and mountains: with the light behind the hill the hill and the walls
lose the glow, and with the light in an open sky the picture stays the same. A Direct3D test program for its cost was
removed from the disk as soon as it was built.

First run in the game, 30 December 2026, 23:12 to 23:16, at the same spot: it rained throughout, storm 1.00. Elwynn's
storm layer scatters at most .01 of direct light, so there was no glow to hide and Ctrl+F5 changed nothing, though every
press was logged. That run says nothing about the shadow itself; it still has to be seen in clear weather. The owner saw
no flicker. The fog took 5.8 to 6.2 ms with it, 5.4 to 5.5 without, and 4.8 to 5.0 without the shafts too. The picture
was a quarter of the size then and is a sixth now, the shader no longer keeps the eight distances in an indexed array,
and nothing is drawn while no layer scatters more than .015. The log says when that changes.

**Seen working by the sun, 30 December 2026, Wandering Isle, 23:24 and 23:25, clear weather.** The sun stood behind a
tree's crown at .597 -.012. From the owner's two pictures of the same view, the mean colour without and with the shadow:

| Place | without | with |
|---|---|---|
| trunk beside the sun | 90 63 39 | 51 35 23 |
| trunk further left | 78 53 35 | 50 33 23 |
| blossoms before the sun | 136 105 68 | 106 80 51 |
| open sky | 255 255 218 | 255 255 219 |

The fog took 2.4 to 2.9 ms with it and 2.3 to 2.8 without in that view, so its cost is lost in the noise.

In Elwynn's rain the fog took 5.8 to 6.3 ms in the same run although the shadow rested. That build worked the shadow out
at every step of the march even where nothing is in the way; the next one skips it there again and took 5.1 to 5.3 ms in the rain at 23:30. In the clear night after it the
fog took 3.0 to 3.2 ms with the shadow and 2.6 to 2.8 without, so by the moon it costs about .4 ms.

**The moon in an open sky.** The owner found it still too bright in that run, with `MoonScatter=1` as in their 3.3.5a
settings. Calculated from the logged Elwynn layers for a sky of 20 45 75, without the client's glow and the grading, the
fog's glow clips blue out to 5 degrees around the moon:

| `MoonScatter` | at the moon | 5 degrees | 10 degrees | 20 degrees |
|---|---|---|---|---|
| 1 | 238 255 255 | 206 248 255 | 151 185 232 | 85 105 138 |
| .5 | 174 209 255 | 151 182 227 | 112 137 174 | 65 80 109 |
| .35 | 149 178 221 | 129 156 195 | 96 117 151 | 57 70 98 |
| .25 | 128 154 192 | 112 134 170 | 84 102 133 | 51 63 90 |

The owner's file is set to .35; the built-in default stays .2. The owner found the moon right with it, 30 December 2026,
23:37, before Stormwind's gate. From the two pictures of that view, with the moon behind a tree, without and with
`LightShadow`:

| Place | without | with |
|---|---|---|
| tree before the moon | 46 65 61 | 22 40 22 |
| its top | 49 66 68 | 23 39 28 |
| tower beside it | 59 79 106 | 52 71 97 |
| sky beside the moon | 192 221 249 | 182 211 244 |

The fog took 2.8 to 3.1 ms with it and 2.5 to 2.9 without. The last 1800 frames held no jump in any of the fog's inputs.

## Colour grading and the start of the interface

`ColorGrading` (0 to 1), `WorldBrightness`, `WorldContrast` and `WorldGamma`, with the 3.3.5a build's rules, order and
dither (`mp_world_grade`), and Ctrl+F6. The curve is the fog data's for the lights around the camera, by its share of
the blend; none in a full storm in Elwynn, whose storm keys carry no curve. As a ghost only the image settings apply.
They need no fog data, so they also work in Pandaria. `WorldFog=0` turns all of it off, as the fog's landmark is used.
The three `Screen` settings for the login and loading screens are not ported.

The grade belongs after the client's glow and before the interface. The frame map cannot tell the two apart: after the
quarter-size passes everything goes to the back buffer without another target change. The glow's last draw reads a
quarter-size picture or one of the screen's size; the interface reads neither. `src/mop/interface_start.cpp` therefore
hooks `IASetPrimitiveTopology` when the glow step begins, waits for a draw on the screen that reads such a picture, and
grades before the first later one that reads none. The hook is then taken out again, so it sees only the few draws
between. The client's four draw routines, `0x1350D0`, `0x135190`, `0x135260` and `0x135340`, all set the topology right
before they draw, with the targets and textures already bound.

The first build hooked the four draw calls themselves. The user saw flickering when moving, 30 December 2026: of every
1800 frames the glow's last draw was missed in 0 to 5, which left them ungraded, and in 2 to 9 no later draw was seen,
so the grade ran at Present, over the interface. The runtime had swapped the draw slots in between, see above.
With the topology hook the next run found the interface in all of 14,400 frames, and the user saw no flicker. If no draw follows, the grade runs at Present; if the glow's last draw is never seen, there is
none in that frame. The log lists these draws once and counts all three outcomes. With the client's glow
off there is no landmark and no grade.

| RVA | What |
|---|---|
| `0x164E3F0` | the screen's five effects, set by `0xD01D10(slot, effect)`; the main one is slot 1 |
| `0x14A13A0` | the glow effect (`EffectGlow.cpp`), the usual main effect |
| `0x14A13A8` | the death effect (`EffectDeath.cpp`, `ffxDeath`), the main effect of a ghost, set at `0x7B104F` |
| `0x14A1398`, `0x14A1390`, `0x14A1380` | nether world, swirling fog and unconscious |

Calculated for Elwynn at the owner's settings (curve 1, contrast .6): of 255, 40 becomes 35, 128 becomes 146 and 200
becomes 241; with the contrast alone 34, 128 and 206. Seen in Goldshire in the evening of 30 December 2026: the user's
screenshots with and without show it, with the interface unchanged. It costs about .3 ms.

## Drifting fog

Two kinds, both from the 3.3.5a build and with its volumes: banks where the fog data carries noise, and small patches
in every other layer (`NoiseAmount`). The 3.3.5a build jitters its samples and averages them over frames. This port has
no such history, so each step samples the mip level whose texel covers half the step, for the patches as well.

Calculated on 30 December 2026 from the volumes and the curve, 60 directions per distance, against a march of 192
steps, for the owner's settings in Elwynn. Values are of 255 on the screen:

| Fog | Distance | Spread of the pattern | Error at 16 steps | Error at 32 steps |
|---|---|---|---|---|
| clear, patches of 3 yards | 120 yd | .47 | .30 | .21 |
| storm, banks | 120 yd | 6.2 | 2.4 | .9 |
| storm, banks | 350 yd | 6.1 | 4.2 | 2.1 |

So the patches cannot be seen at these settings, and the banks can. The march takes 32 steps where a layer has banks
and 16 elsewhere. Of 211 lights on the two old continents 14 have banks in clear weather, ten of them at the
coordinates of the Plaguelands, and 85 in storms.

A program that drew the shader into a picture offline was removed from the disk within seconds of being built, most
likely by the antivirus. It was not rebuilt, and is not part of the project. The shader has therefore not been seen
at work outside the game. In the game the user saw the banks drift, without flicker or stripes, on 30 December 2026.

**Cost.** Measured in that session at 2384x1490: 1.84 ms in clear weather and 4.3 to 6.2 ms in storm fog, against .94
to 1.11 ms before the noise. Much of it was spent where noise cannot show, so a step now samples it only when all of
these hold:

- the layer has begun. A storm's first layer starts at 2100 yards
- for patches, the layer is not all banks, and the step is shorter than 12 texels. Beyond that the mip levels are
  nearly even: their spread is .011 at level 3 and .003 at level 4
- the layer adds more than 1/32768 of light in that step

Calculated for eight kinds of view in Elwynn and Mulgore, 60 directions each: from 128 to 60 samples a pixel in storm
fog, from 32 to 18 in clear weather, and no colour changes by more than .24 of 255. In the
game it then took 3.2 to 3.8 ms in storm fog. Clear weather read 1.4 to 2.3 ms, depending on the view, and 1.9 to 2.0 in the run after it, so no saving is
shown there.

**Second cut, 30 December 2026.** With shafts and lamps the fog took 5.1 to 5.3 ms in Elwynn's rain. The march now

- takes `3 * sqrt(distance)` steps, at least 16 and at most 32 where a layer has banks. The number is not rounded; the
  last step is cut short instead, so no edge shows where it changes. Without banks it stays at 16
- stops once less than 1/128 of the light behind the fog, times the brightest layer, comes through, and takes the fog
  as solid there
- takes the mean of an octave of the banks once a step is longer than half its tile

Calculated for the rain layer of Elwynn, density .0072 and tiles of 50 and 100 yards, 300 directions per distance,
against 200 steps, in values of 255. Over nine kinds of view the steps fall from 32 to 25.4 and the samples from 62 to 32:

| Distance | Error before | Error now |
|---|---|---|
| 40 yd | .13 | .48 |
| 80 yd | .55 | .78 |
| 120 yd | 1.22 | 1.22 |
| 250 yd | 2.29 | 2.29 |
| 500 yd | 1.85 | 1.87 |
| sky, low / middle / high | .09 / 1.39 / 3.44 | .22 / 1.11 / 3.04 |

In the game it then took 3.5 to 3.8 ms in Elwynn's rain, 30 December 2026, 23:49, down from 5.1 to 5.3. The shafts were
still drawn in that run, at strength 1.57, though the client draws no moon in a full storm; they now fade with it.

**Third cut, 31 December 2026: the march at half size.** Near Goldshire at 14:55 the fog took 3.26 ms over 918 frames, all
of it at the full 2384x1490. `mp_zone_fog_half.hlsl` now marches every second pixel of every second row, so a quarter of
them, and adds the lamps there. It keeps the fog's light and what comes through it (`R16G16B16A16_FLOAT`), how far the ray
went, negative for the sky, and the lamps' light (`R16G16_FLOAT`). `mp_zone_fog.hlsl` with `HALF` then fills the full picture:

- a pixel takes the mean of the one, two or four marched pixels around it that fit
- each of them is first stretched to the pixel's own distance: what comes through to the power of the two distances' ratio, and
  the light in proportion
- one fits when both or neither are sky, and the stretching changes the pixel by at most a tenth. The lamps' light
  counts towards that by `apart / (apart + 5 yards)`
- where none fits, the pixel marches its own ray as before, so edges stay as they were

Scene, highlights, the client's glow, shafts and dithering stay at full size. Without `HALF` the shader compiles to the same
instructions as before; one `max` and the reading of the scene moved.

Calculated against the march of every pixel, with leaves of two to four pixels strewn over the view at 12 to 160 yards, 13 to 60 of
100 pixels on an edge, the pictures' rounding included, in values of 255:

| View | Pixels that march themselves | Blocks of 8x4 with one | Error, rms | 99 of 100 | Most |
|---|---|---|---|---|---|
| Elwynn by day | 1.5 % | 17 % | .02 | .16 | .23 |
| Elwynn by night, three lamps | 4.8 % | 33 % | .02 | .10 | .60 |
| Gilneas City by night, eight lamps | .8 % | 5 % | .04 | .17 | .39 |
| Storm fog with banks | 2.0 % | 18 % | .17 | .91 | 1.83 |

The banks' error is below the march's own in the table above. Without the stretching the day's rms is .20 and its most 3.2.
`FogHalfSize` sets it, and Ctrl+F3 goes to the full size and back. The log's cost line now names the parts: shafts with the
water's depth, the light's shadow, the march at half size, and the finish at full size.

In the game on 31 December 2026, switched with Ctrl+F3 from the same spots, in ms of the graphics card per frame:

| Place | Full size | Half size | Of that: shafts, shadow, march, finish |
|---|---|---|---|
| Near Goldshire, 15:38, real rain, eight lamps | 3.46 to 3.66 | 1.60 to 1.75 | .12, .09, .93, .59 |
| Gilneas City, 15:41, clear, eight lamps | 2.09 to 2.26 | .92 to 1.00 | .11, .02, .51, .32 |

No error in the log, and the owner saw the same picture, without outlines or flicker. Under water the fog took .67 to .78 ms. Clear weather near Goldshire was not measured, as it rained throughout.

## Fog for the zones of Cataclysm and Pandaria

`tools/mop/convert_new_lights.py` adds them to the 3.3.5a build's `data/fogdata.bin` and writes
`data/fogdata-5.4.8.bin`, which is installed as `Data\Luxvelum\fogdata.bin`:

```powershell
python tools/mop/convert_new_lights.py data/fogdata.bin <Data folder of the 5.4.8 client> data/fogdata-5.4.8.bin --nights <patch-N.mpq>
```

**Darker nights.** `--nights` names the archive with the darker light table (see "Opening an archive of our own"); leave it out where
that archive is not used. Without it the fog of the new zones keeps the client's own night colours. With the darker nights on, the user found
Gilneas City too hazy, 31 December 2026, 23:40: the scene had a mean of 13 of 255, the fog a brightness of 60. The tool now
adds a fog key at each time of the client's light and scales the fog's colours and its direct light by what the darker table
takes from that light's fog colour and direct light. Emissive luminance in clear weather, before and after:

| Zone | 12:00 | 21:00 | 23:40 | 04:30 |
|---|---|---|---|---|
| Gilneas City | .041, .041 | .041, .016 | .041, .009 | .041, .016 |
| Kezan | .501, .501 | .170, .065 | .083, .019 | .109, .042 |
| The Wandering Isle | .717, .717 | .611, .237 | .232, .051 | .195, .076 |
| The Jade Forest | .632, .632 | .234, .092 | .144, .031 | .267, .104 |

Over 15768 samples of all new lights and hours the share of the scene that the fog hides is the same, and by day no colour moves by
more than 2 of 255. The Classic lights stay byte for byte, as does all of the file without `--nights`. Calculated for the user's view
in Gilneas without lamps, the frame's mean goes from 35 to 21 in clear weather and from 26 to 16 in the storm. Not yet seen in the game.

**Gilneas City made thinner.** The user still found it too hazy at 23:47 that night. The fog hid .52 of the scene at 50 yards, against
.21 in Stormwind, and the lamps in it took the frame's red from 11 to 59. `data/zones.ini` now gives the city, zone 4755,
a density of .30, which leaves the rest of Gilneas alone, as it was thin already and found right. `CataclysmLocalLights` went
from 1 to .7, a lamp gain of 1 as on the old continents, since the lamps would otherwise have won back in the thinner fog what it
no longer hides. Calculated for the user's view: .20 hidden at 50 yards, and the mean red from 44 to 35.

Seen the same night at 23:52: the user found everything right. The log has .20 hidden at 50 yards and a lamp gain of 1.00, and no
frame without fog or jump in the fog. The storm fog was not shown in that run. The city's thickness only fades in with the zone's
number, so for a moment after loading the fog is still the thick one. Eight lamps cost about .9 ms there, 2.3 to 2.4 ms against
1.4 to 1.5 with Ctrl+F8, more than the .25 measured in Goldshire; the reason is not known.

**Water in the new zones.** This is the fog drawn with the camera under water; the port does not draw the water's surface. Until
31 December 2026 a new light took its water from the Classic light whose air was most alike. 31 of the 146 Classic lights have no
fog of their own for water, and there the fog of the air was used in it. At water deeper than 6 yards, read from the map tiles of the
client, the lakes of the Valley of the Four Winds hid .03 of the scene at 25 yards and the sea of the Lost Isles .78.

The tool now chooses the water by itself, from the Classic light whose water has the most similar lighting in the 5.4.8 client.
The thickness of Classic's waters does not follow the client's fog distance (81 pairs, correlation .06), so the choice is
kept to usual waters: .20 to .41 hidden at 25 yards, a brightness of .8 to 3 at noon and no more than that at 23:00, which
42 Classic lights have. The colour is the zone's own. The fog gets thinner where the client sees farther, to half at most, and
never thicker. Calculated at the median of 25 waters in each zone, hidden at 25 yards and brightness, clear weather:

| Zone | Hidden, noon | Brightness, noon | Brightness, 23:00 |
|---|---|---|---|
| The Lost Isles | .78, .17 | 2.05, 2.37 | .604, .188 |
| The Wandering Isle | .39, .17 | 1.34, 2.37 | .092, .188 |
| Twilight Highlands | .22, .40 | 2.07, 1.82 | .402, .077 |
| Vashj'ir | .12, .23 | .18, 1.69 | .061, .643 |
| Uldum | .22, .22 | .06, 1.21 | .003, .125 |
| The Jade Forest | .34, .40 | .12, 2.38 | .003, .111 |
| Valley of the Four Winds | .03, .40 | 2.11, 1.82 | .100, .077 |
| Kun-Lai Summit | .05, .22 | 2.26, 2.24 | .049, .109 |

Classic's own waters have a median brightness of 2.26 at noon and .37 at 23:00. Outside the two water slots of the new lights every
value in the file is the same as before. All waters found in the tiles of five new maps and the two old continents have
types that `mop::LiquidOf` knows, except the fog volumes from 733 on. Not yet seen in the game.

**The tables.** `Light.dbc` has the 3.3.5a layout and units. `LightData.dbc` replaces the two band tables: one row per
light params and time, with 18 colours and three numbers. Compared at the times both clients share, its colours 0 to 7
are the old bands 0 to 7, colour 8 is the old band 9 (the sun), colour 17 the old band 8, and the fog distance equals the
old one in all 2365 cases. `ZoneLight.dbc` and `ZoneLightPoint.dbc` hold zone outlines in world yards, 80 in all.

**Which light a map falls back on.** `0xCA8580` converts every light's place on loading, except those at 0, 0, 0; the
falloff plays no part. `0xCAFCC0` lists a map's lights and puts the one at 0, 0, 0 first; with several, the last in the
table wins, and with none the table's second row stands in. Almost every new map's fallback light has a falloff of a
few yards left in it, which the 3.3.5a converter would take for a sphere, so this tool clears it.

**What is added.** Every light on a map the file did not cover, and on the old continents the lights inside the outlines
of Hyjal, Uldum, the Twilight Highlands and Gilneas and in Vashj'ir. The eight Classic lights in old Hyjal, and the
Classic outline of one of them, make way. Everything else in the file stays byte for byte. Layers come from the Classic
light most alike in the 5.4.8 client's own lighting, as `README.md` describes for Outland and Northrend. An outline whose
light stands on another map gets a copy of it. New lights are numbered from 3000000 (Cataclysm) and 4000000 (Pandaria),
and `RegionOf` in `zone_fog.cpp` takes the region's settings from these numbers by weight, so they fade in at a zone's
border. On 30 December 2026: 712 lights on 102 maps, from 56 of 146 templates, 41 outlines. With Azshara and the
Barrens, 31 December 2026: 724 lights, 59 templates, 44 outlines. With four more old zones, 2 January 2027: 746 lights,
65 templates, 49 outlines.

**Checked against the terrain, not yet in the game.** The blend was recomputed in Python at 40 random places per zone, at
the ground height from the map files. Share of the scene hidden at noon in clear weather, median, at density 1:

| Zone | 50 yd | 200 yd | 1000 yd |
|---|---|---|---|
| Elwynn Forest, for comparison | .05 | .20 | .73 |
| Duskwood, for comparison | .16 | .59 | 1.00 |
| The Wandering Isle | .04 | .14 | .56 |
| The Jade Forest | .06 | .27 | .88 |
| Valley of the Four Winds | .03 | .11 | .63 |
| Krasarang Wilds | .16 | .57 | .99 |
| Kun-Lai Summit | .10 | .38 | .98 |
| Dread Wastes | .10 | .39 | .98 |
| The Lost Isles | .04 | .16 | .62 |
| Gilneas | .14 | .70 | 1.00 |
| Deepholm | .08 | .32 | .98 |
| Uldum | .02 | .08 | .43 |

The thickest places, Gilneas City, the Vale of Eternal Blossoms at midnight and storms in Kun-Lai and the Valley of the
Four Winds, are those where the client's own fog distance is shortest (56 to 139 yd). `CataclysmDensity` and
`PandariaDensity` started at .7, the shipped value for Northrend, whose fog is derived in the same way. At .7 the owner
called the fog of the Wandering Isle a bit too thin (30 December 2026; opacity .04 at 100 yards and .22 at 500), so
`PandariaDensity` is now 1, for .06 and .30 there. At .7 the owner called Gilneas fine and Kezan too thin (.11 at 100
yards and .52 at 500 at 21:41), so `CataclysmDensity` stays at .7 and Kezan has `KezanDensity`, 1.4, calculated at .22
and .80. Kezan shares map 648 with the Lost Isles; its areas lie at x -10650 to -6950 and theirs at -1050 to 4250, so
`RegionOf` divides them at -4000. With these values the owner called both Kezan and the Wandering Isle good the same
evening. The other zones of Cataclysm and the mainland of Pandaria have not been judged.

185 of the new lights draw no sun halo, by the 3.3.5a rule on the sky model's flags; the Vale of Eternal Blossoms is
among them, and whether its sky shows a sun is still to be seen.

Lamps there glow by their own look (see Lamps). Further down come Azshara, the Barrens and four more zones that Cataclysm
changed on the old continents; the rest of those continents keep their Classic fog.

**The sun at the Singing Pools.** On 1 January 2027 the owner found it too bright: in the screenshot the sky is 255 255 255
from edge to edge. Lights 3389 to 3392 of the Wandering Isle all use the client's params 1071. Against the isle's general
light 3525 their fog distance is 278 yards and not 611, so their fog and its sunlight are 2.2 times as dense, and the
client's own glow is .50 and not .10, which already lifts their fog colour 151 163 173 to 206 228 247. The sky has little
room left for the sun. The tool first scaled the strength of the sun in the layers of these params to .07; the
density, the colours and the shafts stayed. Calculated for a sky in the client's fog colour, by the angle from the sun:

| Sun | 5 degrees | 10 | 20 | 30 | 45 |
|---|---|---|---|---|---|
| 1 | 255 255 255 | 255 255 255 | 255 255 255 | 255 255 255 | 255 255 255 |
| .25 | 255 255 255 | 255 255 255 | 255 255 255 | 247 255 255 | 233 255 255 |
| .07 | 255 255 255 | 241 255 255 | 231 255 255 | 227 250 255 | 223 245 255 |

With it the clouds came back, but the owner still found it slightly too bright the same evening: the open sky measured 246
to 255 in red, 232 to 253 in green. What was left is the fog's own colour, .74 .88 1.00 against .32 .37 .43 in the
client's fog, under the client's glow. `SUN_AND_FOG_SHARES` now has .04 for the sun and .65 for the fog's colours.
Calculated for a sky like that one, 172 160 172 before the fog and the glow:

| Sun, fog colour | 5 degrees | 10 | 20 | 30 | 45 |
|---|---|---|---|---|---|
| .07, 1 | 255 255 255 | 255 255 255 | 247 253 255 | 240 248 255 | 236 244 255 |
| .04, .65 | 244 242 255 | 229 228 247 | 218 218 236 | 208 211 228 | 205 208 225 |

No rule by the client's glow was made of it: Mulgore has .50 as well and was approved. Only these four lights differ in the
new file. The owner called it right with the second step, 1 January 2027, and in the same session set the isle's density
(zone 5736) to .37 and `Haze` from .4 to .22 in the panel, both saved. The first thins the fog of the whole isle, the second
that of every zone.

**Azshara and the Barrens.** Until 31 December 2026 they had Classic's lights, which cover only parts of them: the general
light of Kalimdor, 191, made up 64 % of Azshara, 55 % of the Northern Barrens and 56 % of the Southern Barrens. The client
has outlines for them, ZoneLight 141 (Azshara, light 247), 153 (both Barrens, light 193) and 154 (the inner Southern Barrens,
light 206). The tool now takes these three and the client's 12 lights inside them, in place of 15 Classic ones. They are
numbered from 2500000, below the numbers of Cataclysm, so that `RegionOf` keeps them in the old world's region. They are
converted last, so that every other light in the file keeps its content; compared light by light, none differs.

Noon fog distances grew from 3.3.5a to 5.4.8: Azshara 620 to 1667 yards, the Northern Barrens 500 to 833, the Southern
Barrens 542 to 833. Azshara's light 247 has the same lighting params in both clients, but the light most alike among the
templates is an unrelated one, 325, whose storm hid .07 at 50 yards where Azshara had .51. So 247 keeps its own Classic
layers, thinned by the longer fog distance (667 yards before, at most to half), and since its Classic storm has no fog of
its own, it takes the storm of light 191, as lights 193 and 206 do.

The Southern Barrens are a zone of their own in this client, 4709, which `zones.ini` did not list, so they ran at density 1
while the Barrens have .30. They now have the Barrens' factors. Share hidden, median of 60 places, at 50, 200 and 1000 yards:

| Zone | Clear noon, before | after | Storm, before | after |
|---|---|---|---|---|
| Azshara | .05, .23, .89 | .04, .19, .89 | .51, .94, 1.00 | .34, .81, 1.00 |
| Northern Barrens | .01, .06, .38 | .00, .04, .28 | .20, .59, .99 | .20, .59, .99 |
| Southern Barrens | .04, .18, .79 | .00, .04, .28 | .52, .95, 1.00 | .20, .59, .99 |

At 1500 places in the Eastern Kingdoms nothing changed. In Kalimdor the changed places lie in the two zones, in the sea off
them and at the edges of their neighbours (7 of 32 places in Durotar, 13 of 105 in Stonetalon, 6 of 45 in Mulgore). The largest steps across the borders are at older small lights, 220, 235
and 209, and were there before. Not yet seen in the game.

**Western Plaguelands, Silverpine, Dustwallow and Thousand Needles.** Added the same way on 2 January 2027, from five more
outlines: 145 (west of the Western Plaguelands, light 2546), 146 (their southeast, light 31), 158 (Silverpine, light 28),
295 (Dustwallow, light 198) and 300 (Thousand Needles, light 230). 36 Classic lights now make way in all. A Classic light
that moved is skipped by the search for the most alike, so the first trial gave lights 28, 31, 230 and 253 unrelated layers.
`CONTINUED_LIGHTS` names the Classic light that each continues; they keep its layers, scaled by the fog distance, and its water
fog. Light 253 has no storm fog of its own and takes that of 198. Lights 2812 to 2820 in Thousand Needles follow the light
around them, as their own match was 2.7 times thicker. 2546, 2618, 2619, 2682 and 2683 keep their clear fog in storms.

`zones.ini` did not list the Western Plaguelands, whose moon halo therefore ran at 1. They now have the Eastern Plaguelands'
halo factors. Share hidden, median, at 50, 200 and 1000 yards, at density 1 and haze 1:

| Zone | Clear noon, before | after | 22:00, before | after | Storm, before | after |
|---|---|---|---|---|---|---|
| Western Plaguelands | .31, .82, 1.00 | .08, .37, .95 | .30, .80, 1.00 | .17, .59, 1.00 | .31, .82, 1.00 | .08, .37, .95 |
| Silverpine | .08, .32, .94 | .09, .35, .97 | .12, .43, .99 | .12, .46, .99 | .11, .40, .98 | .09, .35, .97 |
| Dustwallow | .13, .60, 1.00 | .33, .93, 1.00 | .13, .61, 1.00 | .28, .90, 1.00 | .25, .84, 1.00 | .33, .93, 1.00 |
| Thousand Needles | .05, .21, .86 | .08, .36, .99 | .11, .41, .99 | .14, .56, 1.00 | .52, .95, 1.00 | .52, .95, 1.00 |

The Western Plaguelands healed in Cataclysm and their fog is thinner in the client too. Dustwallow is thicker because its own
swamp fog now covers all of it; half of it had Kalimdor's general light. The fog of the four zones dims with the darker nights.

Every light outside these zones keeps its content. Of 1500 places in the Eastern Kingdoms 101 changed and of 1500 in Kalimdor
87, in the four zones, the sea and the edges of their neighbours. The largest new step across a border is .26 at noon, .17 at
22:00 and .60 in a storm, against .26, .22 and .58 before. Not yet seen in the game.

First seen in the game on 30 December 2026. The zone fog came up on the Wandering Isle (map 860, light 4003525), in
Kezan (map 648, light 3001914) and in Gilneas (map 654, lights 3001917, 3001930 and 3001945, blended at their borders),
with the client's direct light matching the fog data. In Gilneas City at night (screenshots with the fog on and off)
the opacity was .31 at 50 yards, .53 at 100 and .98 at 500, and the fog took 1.3 ms. The clocks of the Wandering Isle
and of the client differ: the island's stands at .6667 (16:00).

## Stage 3 reconnaissance — the frame inputs

The fog needs more than geometry, and the two kinds of input come from different places.

**Geometric** — camera position, the view and projection matrices. These exist on the GPU side as well: the client
uploads them to constant buffers every frame, and the exact matrices it renders with can be taken from there,
without reading a single client global. Taking them from the client instead means reading its camera, and then
rebuilding matrices that must agree exactly with the depth buffer already captured, or the fog's depth
reconstruction is wrong.

**Semantic** — map id, day fraction and the light tables are not known to be on the GPU side. Fog colour, fog
distance and the light's direction are, in the frame buffer above. The rest can only come from the client's own memory, which is what the 148 addresses of the
3.3.5a `engine.cpp` represent.

### Anchors found

The client keeps its `__FILE__` strings, and the build path confirms the branch:
`d:\buildserver\wow\3\work\wow-code\branches\wow-patch-5_4_8-branch-fastpatch-0\...`

| Anchor | Address | References |
|---|---|---|
| `Camera.cpp` | `0x140EB4068` | 54, across 38 functions, spanning RVA `0x1EF310` to `0x74E420` |
| `CameraManager.cpp` | `0x140EFFD90` | |
| `CameraMode*.cpp`, `CameraTarget.cpp` | `0x140F0A168` onward | the camera mode hierarchy |
| `WorldFrame.cpp` | `0x140F0A31F` | |
| `WorldView.cpp` | `0x140F43B1F` | |
| `FMapWeather.cpp` | `0x140F436FF` | weather, which carries fog |
| `farclip`, `horizonFarclipScale` | `0x140F43438`, `0x140F433C8` | the CVar names |
| `Time_Win32.cpp` | `0x140E94FD0` | |

### What did not work, and why it matters

`CGxDevice`'s methods are **virtual**, so a search for direct calls to `CGxDeviceD3d11::DeviceSetFormat`,
`ILoadD3dLib` or the device-creation function finds none: the client reaches them through a vtable. The vtable
fragment holding `DeviceSetFormat` sits at `0x140EAA478`, but walking it from there yields only four entries and
no write site, so the full table and the constructor that installs it have not been pinned down yet. Reaching the
`CGxDevice` singleton that way, and through it the matrix stack, is therefore not yet a finished route.

Frequency analysis over the 38 `Camera.cpp` functions gives candidate globals — `0x14141C2D0` with six
referencing instructions, and a cluster at `0x141461844` to `0x141461854` — but nothing that identifies itself as
the camera without being read in a running client.

**The lesson of Stages 0 to 2 applies here too.** Every assumption that survived static analysis in those stages
had to be corrected against a running client: the three device calls, the already-readable depth buffer, the
repeatedly remade scene depth. Candidate addresses for the camera should be logged from the game and checked
against what the player is doing, not trusted because the disassembly looks right.

## Verifying these addresses

`tools/mop/verify_offsets.py <client.exe>` checks the timestamp, the image base, 90 byte guards, 39
RIP-relative targets and the four string anchors of `ILoadD3dLib`. It passes on `Wow-64.exe` and on
`Wow-64-rebuffed.exe` and fails every guard on the 32-bit `Wow.exe`, which is the check that it has teeth. Run it
against the owner's client before trusting a build, and after any client patch.

## Open — still to establish

The addresses above carry Stage 0 only. Still unestablished, each needing the same treatment:

- the world-render call site, the opaque M2 pass, the liquid surface pass and the screen-effects pass — the
  3.3.5a counterparts are `engine::kWorldRenderSite` and its neighbours
- the camera and the frame's view and projection matrices
- the `LightIntBand` records, for choosing the matching `fogdata*.bin`
- `IDXGIFactory::CreateSwapChain`, which names the rendering device and gives the swap chain Stage 1 needs

## Opening an archive of our own

`Data\patch-N.mpq` holds a `DBFilesClient\LightData.dbc` with darker nights. The client does not open it by itself.

- Update archives are found by `wow-update-base-*.mpq` (`0x9791`) and sorted newest first (`0x1EFD0`); builds above
  18414 are dropped (`0x1EFEA`). With streaming on, `0x5390` then skips every archive the download manifest does not
  list (`0x54A30`). Tried 30 December 2026: `wow-update-base-18414.MPQ` stood first in the list at `0x1182010`, yet the
  client never held the file open, while it held `wow-update-base-18273.MPQ`.
- `0x1C3F0` opens an archive: path, priority, flags from `0x118100C`, and where to put the handle. `rebuffed.dll` opens
  `Data\rebuffed.mpq` through it with priority `0x200`; `light_archive` does the same with `0x201`.
- The count at `0x1273528` is `0x80` while the archives load and their number afterwards (89 seen, `0x99E5`).
- The light table's row count is at `0x135E798` (`0xCB1C15`) and still -1 at the login screen, so opening the archive
  when Direct3D starts is early enough. The rows of a light lie together, sorted by time; `0xCB1BE0` walks them without
  a limit and blends linearly over 2880 half-minutes.

The log names the table's rows once in the world: 5686 is the client's own table, 8416 the darker one.
`DarkerNights=0` leaves the archive closed. The archive is made from the client's own files and is not in this repository.

**Why it matters for the rain fog.** The user could not see it at night in Elwynn, 30 December 2026, 23:54, though the
log had it at full strength. The fog data darkens with the hour, but the client's rain light there, light parameters 578,
is a single key, so rain at 23:00 is lit as at noon and the fog had the scene's own brightness. Direct and ambient light
together, linear luminance:

| Elwynn | Noon | 22:54 |
|---|---|---|
| rain, 5.4.8 and stock 3.3.5a | .207 | .207 |
| rain, the user's 3.3.5a with its darker nights | .205 | .035 |
| rain, 5.4.8 with this archive | .207 | .046 |
| clear, 5.4.8 | .463 | .253 |
| clear, 5.4.8 with this archive | .463 | .056 |

No light of the 1207 changes its direct, ambient or fog colour between 06:30 and 19:10.

**Seen in the game, 31 December 2026, 00:09 and 00:10, Elwynn's rain.** The log read 8416 rows. From the user's two
pictures of nearly the same view, without and with the fog: open sky 23 24 25 and 38 43 53, the tower at the gate
16 16 18 and 37 41 52, the road ten yards ahead 32 30 24 and 39 36 32. The fog took 3.3 to 4.3 ms.

## The settings panel

`Insert` opens and closes a window over the game with a slider or a box for 65 settings, like the 3.3.5a build's. `Overlay=0` keeps it
off, and so does `WorldFog=0`. It is Dear ImGui 1.92.9b, the same pinned release as the 3.3.5a build, with its Direct3D 11 back end.

**One table.** `src/mop/settings.cpp` holds every setting once: key, group, label, help, limits and where its value lives. The start reads
the ini through it, the panel draws from it, and Save writes the changed lines through it. Saving two values on a copy of the owner's ini
changed those two lines of 154 and kept every comment.

**Live values.** `ApplySettings` hands the values to the modules' `Update...` functions, which log nothing and load nothing. Two settings
need more than a new constant:

- `WaterWaves` and `WaterWind` need new wave patterns. A thread of its own makes them, and `SimulateWaterWaves` swaps the buffer when they
  are ready.
- `LocalLightPhase` needs a new lamp table. The log measured 1.3 ms for one, so it is made on the spot.

**Keys.** Ctrl+F3, F4, F5 and F8 now flip the setting itself, so the panel shows them and Save keeps them. Ctrl+F6, F7, F9, F10, F11 and
F12 only compare; they are under Compare in the panel and go back at the next start.

**Input.** The client imports `GetMessage`, `PeekMessage`, `GetAsyncKeyState` and `GetKeyState` from `user32.dll` but no raw input
functions and no DirectInput, so its input can be held back in the window procedure. `panel_host` puts its own procedure before the
client's only while the panel is open. It keeps mouse buttons and the wheel over the panel, and keys only while a value is being changed or typed. A button's release goes
to whoever got its press, so a camera turn begun before the panel opened ends normally. `Insert` itself is read with `GetAsyncKeyState`,
as the Ctrl keys are; Shift+Insert stays the client's paste.

**Drawing.** The panel is drawn in `Present` after all passes, with the hooks suspended and the pipeline state put back. The DLL now also
imports `D3DCOMPILER_47.dll`, part of Windows, for the panel's two small shaders.

**Its first run**, 31 December 2026, Elwynn at 18:17 server time in the storm. The panel opened and closed twice, `Density` and `Haze`
changed live, and the log had no errors. The window and `Present` are on the same thread. The owner reported that everything works. The log
has no saved line and no change of `WaterWaves`, `WaterWind` or `LocalLightPhase`, so those are still to be seen in the game.

## Flames, spells and other see-through models in the fog

The fog used to be drawn after the whole world, so a flame took the fog of the hill behind it. `TransparentFog=1`, as in the 3.3.5a
build, draws the fog before the see-through models and gives each of them fog for its own distance. Ctrl+F2 flips it.

**The moment.** `0xA0CB70` draws the see-through part of the world, in two orders. It asks the world's `0x1C5C`, the camera's liquid. With
the camera out of the water it draws the liquids (`0xA0C960`), the models beyond the surface (pass 4), the weather, the surface
(`0xA0CA10`), the see-through map objects (`0xA191F0`), the models on the camera's side (pass 3, return address `0xA0CD7C`), the last
models (pass 6, `0xA0CD8A`) and `0xA04D60` (`0xA0CD9C`); `0x9DCEE0` follows the world (`0xA0D312`). With the camera in the water the order
from `0xA0CDA1` is the other way round. The hook on `IASetPrimitiveTopology`, which
`0x1350D0` and its three sisters call before every draw, looks for one of those four addresses among the callers of each blended draw.
The first hit draws the fog.

The solid world before it has more than 600 blended draws a frame, and finding the callers of one takes about 2 µs. So the hook remembers
where on the stack the return address of the solid world's call (`0xA0D301`) lies and skips every draw while it is there; the call of the
see-through part right after it overwrites that place. During that call the return address `0x70` bytes below tells which step is being
drawn, so the grass and the water, some 300 blended draws a frame, are skipped as well. The first run, 1 January 2027, still lacked this: it gave up after 600 searches in
every frame, took 1.2 ms of the processor and changed nothing in the picture. The second run found no moment either, in Elwynn, in
zone 6452 and in Gilneas City: it watched the addresses of the order for a camera under water. Nothing of the client is patched. With the camera in a liquid, or when no such draw comes, the fog is drawn at
the glow step as before.

**The shaders.** The client keeps every shader in a table by name: five tables of `0x50` bytes at `0x129F350`, looked up by `0x1FAA20`.
`client_effects.cpp` finds the name of the shaders in use there. The models' vertex shaders `Diffuse_*`, `CDiffuse_*` and `Color_*` work
out `f = min(max((z - c26.w) c26.x + c26.y, 0) ^ c26.z, 1)` from the view depth z, and the pixel shaders `Combiners_*` and `Illum` blend
`lerp(c2.rgb, colour, f)`. Rain, map objects and the ground have other formulas and are left alone; `LitSphere_*` and `ShadowMonk*` have
no fog at all.

**The constants.** The client keeps a copy of each stage's constants at `0x1298230 + stage * 0x1010`. For a fogged draw both copies go
into buffers of ours with `c26` and `c2.rgb` changed, bound in slot 0 for that draw. The client's own buffers come back for the next draw
that takes no fog and at every change of target. A draw through another lens than the world's is left alone.

**The line.** `effect_line.cpp` marches the zone's layers on the processor along 15 rays over the picture, 16 depths each, without the
noise, the lamps and the shadows. The linear fog becomes one opacity on the screen that is exact over black and white, as in the 3.3.5a
build. A model whose place is known from `c27` to `c29` (one model, or its first bone) gets the fog at that place. Models drawn many at a
time, and particles given in world coordinates, get one curve for the whole picture. Blends that add light fade to black, those that darken to
white, those that double to grey.

Negative powers are allowed for `c26.z`, because near fog lifts dark colours steeply. Over 95 random cases of the shipped layers the
greatest error of the curve had a median of .032, and .053 in nine of ten; with the powers 1 to 8 alone it was .069 and .108. Rays at the
edge of the picture differ from the one curve by .051 in the median within 150 yd.

**The third run**, 1 January 2027, 22:05, found the moment in every frame with the camera out of the water, always at the first models on
the camera's side. 38 to 161 draws a frame took their own fog, nine in ten of them in their place, and none came through another lens. The
game's own line for all of them was the same, from `c26` = -.000769 1 2.42 0. Left alone were the rain (`rain`, `patter`), text
(`RebuffedMSDF`), `ProjTex2D` and the `Default_*` shaders, 67 to 110 draws a frame. The processor took .9 to 1.2 ms a frame, mostly for
the callers of the grass; the fourth build no longer asks for those.

**The fourth run**, 1 January 2027, 23:39 to 23:42, near Goldshire at night in the rain: the moment in every frame, 52 to 179 draws fogged,
30 to 49 left, no error. About 3 draws a frame are asked for their callers and 850 to 1280 skipped; the processor takes .48 to .67 ms.
In the owner's two pictures, with the switch on and off, the near lantern keeps its glow with the switch on and the far ones are dimmer with
distance. The rain is clearer with it, because it is drawn after the fog and has none, as in the 3.3.5a build, where testers
liked that. The haze over the road and around the bushes differs between the two pictures for another reason, the drifting banks: with the
switch off and the camera still, the fog added 27, 7 and 27 of 255 to the picture's red at 23:40:58, 23:41:03 and 23:41:08. With the switch
on, the log's "before the fog" is measured at the glow step and so already holds the fog. Which picture had the switch on is told by the rain.

**The fifth session**, 1 January 2027, 23:47 to 2 January, 00:30, the same build: Stormwind, Elwynn, the Deeprun Tram, Ironforge, Searing
Gorge, Burning Steppes and Redridge, in clear weather and rain. The owner reported that all of it looks good. 371761 of 374996 frames had
the fog before the effects and none was refused. Of the other 3235, 1992 were under water in Stormwind's canals, to the frame as many as saw
the water from below. In the rest the client asked for no see-through draw at any of the four places, so there was nothing to fog apart.
Up to 289 draws a frame were fogged, and the processor took .36 ms in the median and .98 at most. New among those left alone: `Lightning`,
`ShadowMonk*` and `DNGlareQuery`, none of which has the models' fog.

**The log** names each new pair of shaders drawn after the fog once, with its blending, place, the game's line and ours, and every 1800
frames how often the moment was found, by which address, how many draws were fogged or left, and the processor's time.
