# Spec: Mouse Without Borders — Wire-Compatible Protocol Library & Tests (`T5.1`)

This spec is self-contained. Workers must implement solely from it and `tailored` files. Do **not** inspect `main` or git history.
Compatibility target: the **current stock PowerToys MWB protocol "MWB\x01"** (AES-256-GCM `AuthenticatedStream`). The legacy AES-CBC protocol of older stock releases is **out of scope** and must not be implemented.

## Scope & Constraints
- **Allowed directories:**
  - `src/modules/MouseWithoutBorders/MouseWithoutBordersLib/` (new static library)
  - `src/modules/MouseWithoutBorders/MouseWithoutBorders.UnitTests/` (new native CppUnitTest DLL)
- **Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `docs/`, `src/common/`, `src/runner/`, `src/settings-ui/`, `ModuleInterface/`, `Runtime/`, other modules.
- Windows 11 only (`WindowsTargetPlatformMinVersion` `10.0.22000.0`, SDK `10.0.26100.0`); configurations **`x64` and `ARM64` only** (no `Win32`); no x86/x64-only intrinsics/asm; pure C++23 (`stdcpplatest`), `/W4 /WX`, no ATL, no C#/.NET, no `SpectreMitigation`.
- Allowed system libs: `bcrypt.lib`, `ncrypt.lib`, `ws2_32.lib`, `crypt32.lib` (Base64 via `CryptBinaryToStringW`/`CryptStringToBinaryW` is fine). **No new third-party deps** (no zlib — see §9 for in-house deflate/inflate).
- WIL (`packages\Microsoft.Windows.ImplementationLibrary.1.0.260126.7`) and `src/common/` JSON helpers (`common/utils/json.h`, `winrt::Windows::Data::Json`) may be used, mirroring how `src/modules/powerdisplay/PowerDisplayLib/` consumes them.
- Static lib `.vcxproj` must contain `<AdditionalOptions>/FS %(AdditionalOptions)</AdditionalOptions>` (MSVC 14.51 C2471 PDB collision).
- Test `.vcxproj` must mirror `src/runner/UnitTests/UnitTests-Runner.vcxproj` Code Analysis handling: add `$(VCInstallDir)Auxiliary\VS\UnitTest\include;$(VCInstallDir)UnitTest\include` to `<ExternalIncludeDirectories>` and `<CAExcludePath>`, and suppress warning `26466`.
- All network input is untrusted: every length/index must be bounds-checked before use; never trust sizes from the peer beyond the limits stated here.

## Projects & GUIDs
| Project | Path | GUID | Type | TargetName |
|---|---|---|---|---|
| Lib | `MouseWithoutBordersLib/MouseWithoutBordersLib.vcxproj` | `{6B1E7C3A-2F44-4E6B-9A51-3C8D0E5F7A10}` | StaticLibrary | `MouseWithoutBordersLib` |
| Tests | `MouseWithoutBorders.UnitTests/MouseWithoutBorders.UnitTests.vcxproj` | `{6B1E7C3A-2F44-4E6B-9A51-3C8D0E5F7A11}` | DynamicLibrary (CppUnitTest) | `MouseWithoutBorders.UnitTests` |

Output dir: `$(RepoRoot)$(Platform)\$(Configuration)\` (tests may use a `tests\MouseWithoutBorders\` subfolder like other suites). Namespace: `mwb`.

Suggested module layout (names are suggestions; public API must cover the behaviour):
`Crypto.{h,cpp}` (PBKDF2, AES-GCM, SHA-512, RNG), `MagicHash.{h,cpp}`, `AuthenticatedStream.{h,cpp}`, `Packet.{h,cpp}`, `MessageFrame.{h,cpp}`, `MachinePool.{h,cpp}`, `MachineMatrix.{h,cpp}`, `ClipboardWire.{h,cpp}`, `Deflate.{h,cpp}`, `PairingKey.{h,cpp}` (generator, validation, codecs), `SessionPolicy.{h,cpp}`, `Settings.{h,cpp}`, `Transport.{h,cpp}` (Winsock wrapper + `IByteStream` interface so tests can use an in-memory pipe).

---

## 1. Ports & connections
- `TCPPort` setting, default **15100**.
  - **Clipboard/file bulk channel** listens on `TCPPort` (15100).
  - **Message channel** (input, control) listens on `TCPPort + 1` (15101).
- Listeners bind on all interfaces (IPv4 `INADDR_ANY`; IPv6 dual-stack optional).
- Every connected machine pair has one message connection; whichever side initiates is the **client** (`isClient = true`), the accepter is the **server**.
- Socket options for message connections: `TCP_NODELAY = 1`, `SO_SNDBUF = SO_RCVBUF = 32 * 10000` (320000), send timeout 500 ms. Connect/identification receive timeout 60000 ms (`CONNECT_TIMEOUT`).
- Clipboard connections: `TCP_NODELAY = 1`, send/receive timeout 30000 ms, buffers 1024000.
- Whole `AuthenticatedStream::Open` handshake (§3) must finish within **10 s**, else the socket is closed.

## 2. Pairing key & magic number
### 2.1 Key normalization & validation
- User input: remove **all whitespace** (regex `\s+` → ""). A key is valid iff, after normalization, `length >= 16` **and** it does **not** start with `mwb-dpapi:` (ASCII case-insensitive).
- Error string (exact): `Key must have at least 16 characters in length (spaces are discarded). Key must be auto generated in one of the machines.`
- Validation vectors (input → valid after normalization):
  | input | valid |
  |---|---|
  | `mwb-dpapi:v1:AQID` | false |
  | ` MWB-DPAPI:v2:AQID ` | false |
  | `mwb- dpapi:v1:AQID` | false (normalizes to `mwb-dpapi:v1:AQID`) |
  | 16 spaces | false |
  | `123456789012345` | false |
  | `1234 5678\t9012\r\n3456` | true |
  | `MwbEncryptionTestKey1234` | true |

### 2.2 Random key generator
- Length 16. Character sets in order: `abcdefghjkmnpqrstuvxyz`, `ABCDEFGHJKMNPQRSTUVXYZ`, `123456789`, `~!@#$%^*()_-+=:;<,>.?/\|[]`.
- Loop: for each set in order, take one byte from a CSPRNG (`BCryptGenRandom`), append `set[byte % set.size()]`; stop as soon as length reaches 16 (so the result cycles lower/upper/digit/symbol ×4).

### 2.3 Magic number (`Get24BitHash`)
- If the key is empty → 0.
- `buf[32] = {0}`; for `i < 32 && i < key.length`: `buf[i] = (uint8_t)(key[i] & 0xFF)` (low byte of each UTF-16 code unit).
- `h = SHA512(buf)`; then 50000 times `h = SHA512(h)` (total 50001 hashes).
- `magic = (uint32_t)((h[0] << 23) + (h[1] << 16) + (h[63] << 8) + h[2])` computed in **uint32 modulo 2^32** (note `<<23`, not `<<24`; bits overlap intentionally).
- Vectors:
  - `MwbEncryptionTestKey1234` → h0=5e h1=30 h2=2c h63=26 → **`0x2F30262C`**
  - `ABCDEFGHJKMNPQRS` → h0=23 h1=49 h2=00 h63=fa → **`0x11C9FA00`**

## 3. `AuthenticatedStream` (every TCP connection, both channels)
### 3.1 Hello exchange
- Hello = 38 bytes: `"MWB" 0x01` (4) ‖ `channel` (1: `1` = clipboard, `0` = message) ‖ `role` (1: `1` = client, `0` = server) ‖ 32-byte CSPRNG challenge.
- Each side writes its hello, flushes, then reads exactly 38 bytes.
- Remote hello must start with `4D 57 42 01`, else fail with **UnsupportedProtocolVersion** (runtime shows: `Update Mouse Without Borders on both computers to the same version. Keep your existing pairing key.`).
- Remote channel byte must equal local channel byte and remote role byte must be the opposite (`client` expects `0`, server expects `1`), else fail (`The connection channel or role does not match.`).
- `transcript` (76 bytes) = **client hello ‖ server hello** (always client first, regardless of local role).
- Empty/whitespace pairing key → fail before sending anything (`Pairing setup is required.`).

### 3.2 Key derivation
- `PBKDF2-HMAC-SHA512(password = UTF-8(key), salt = transcript, iterations = 100000, dkLen = 64)` (`BCryptDeriveKeyPBKDF2` with `BCRYPT_SHA512_ALGORITHM` HMAC handle).
- `K_c2s = dk[0..31]`, `K_s2c = dk[32..63]`. Client sends with `K_c2s`, receives with `K_s2c`; server the reverse. Zero `dk` after use (`SecureZeroMemory`).

### 3.3 Records
- Wire record: `len` (u16 **big-endian**, plaintext length) ‖ ciphertext (`len` bytes) ‖ GCM tag (16 bytes).
- AES-256-GCM, 12-byte nonce = 8 zero bytes ‖ u32 **big-endian** sequence number. Separate send/receive counters, each starting at 0, incremented per record. If a counter would be `0xFFFFFFFF` → fail (record limit).
- AAD = the 2 header bytes.
- `MaxPayload = 16384`. Writer splits larger writes into ≤16384-byte records. Reader rejects `len > 16384` before reading the body.
- Any tag failure, short read, or malformed record **aborts** the stream (close transport; all further I/O fails).
- An **empty record** (`len = 0`) is a control marker:
  - Record #0 in each direction = **key confirmation**: immediately after derivation, each side writes an empty record (and flushes) and must read an empty record as the first record from the peer. Only then is the stream usable.
  - Later, an empty record = **end of writing** (`CompleteWriting`); reader returns EOF (0) from then on.
- Empty records are flushed immediately.

### 3.4 Known-answer vectors
Pairing key `MwbEncryptionTestKey1234`; client challenge = bytes `00..1F`; server challenge = bytes `40..5F`.

Message channel (channel byte 0):
```
CLIENT_HELLO = 4d5742010001000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f
SERVER_HELLO = 4d5742010000404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f
K_c2s        = 6ade8dd28e42d5b4f4e910427ef8e10c5c9cd744c900dc8822f20c1507b678ec
K_s2c        = 9ce36c9873e39fb8092e0824473b204355d4e6cd3e8d8d7e6cabcc08a4cfac27
client rec#0 (empty)            = 0000858490387f0f8857782cfd46cb4e693b
server rec#0 (empty)            = 000005fa4be94148a9017bb4dcda87907559
client rec#1 "hello" (ASCII)    = 00055e9051f60b6f7d5003145d587885d3634d408edaa4
server rec#1 bytes 00..3F (64B) = 0040249e4ab9ca005b5e740076fcdb44b0b3add20b2cc34a2c33fa9631edca9ec78057f6e03721e88ac14bbdb82bb9fb587028e9e4de8e80a18c997ef4ecfe0986b9196e13f5675b0c6c84189b8afeada6c8
```
Clipboard channel (channel byte 1):
```
CLIENT_HELLO = 4d5742010101000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f
SERVER_HELLO = 4d5742010100404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f
K_c2s        = 02865a5d7e06d0bd757bb1148cf387e93bdb842de095b29342eede169183507e
K_s2c        = 3edc08df16c72a73b08124b1ba23a53e9505d8ecc2374f43068119951e271572
```
The implementation must allow injecting the challenge (test hook / RNG interface) so these vectors are reproducible.

## 4. Packet (`DATA`) binary layout
All integers **little-endian**. Small packet = **32 bytes** (`PACKAGE_SIZE`), big packet = **64 bytes** (`PACKAGE_SIZE_EX`). Union-style overlapping fields:

| Offset | Size | Field(s) |
|---|---|---|
| 0 | 4 | `Type` (i32 `PackageType`). On the wire byte0 = type, byte1 = checksum, byte2–3 = magic (see §5) |
| 4 | 4 | `Id` (i32, per-sender increasing counter) |
| 8 | 4 | `Src` (u32 machine ID) |
| 12 | 4 | `Des` (u32 machine ID; `0` = NONE, `255` = ALL) |
| 16 | 8 | `DateTime` (i64) — overlaps below |
| 16 | 16 | `MOUSEDATA` { `X` i32 @16, `Y` i32 @20, `WheelDelta` i32 @24, `dwFlags` i32 @28 } |
| 24 | 8 | `KEYBDDATA` { `wVk` i32 @24, `dwFlags` i32 @28 } |
| 16,20,24,28 | 4 each | `Machine1..Machine4` (u32) |
| 16 | 4 | `PostAction` (u32: `0` Other, `1` Desktop, `2` Mspaint) |
| 32 | 32 | `MachineName`: ASCII, right-padded with spaces (`0x20`) to 32; truncate longer names to 32; read = ASCII-decode 32 bytes then trim whitespace (also strip `\0`). Non-ASCII chars encode as `?` (0x3F). |

### 4.1 `PackageType` values
```
Invalid=0xFF Error=0xFE Hi=2 Hello=3 ByeBye=4 Heartbeat=20 Awake=21 HideMouse=50
Heartbeat_ex=51 Heartbeat_ex_l2=52 Heartbeat_ex_l3=53 Clipboard=69 ClipboardDragDrop=70
ClipboardDragDropEnd=71 ExplorerDragDrop=72 ClipboardCapture=73 CaptureScreenCommand=74
ClipboardDragDropOperation=75 ClipboardDataEnd=76 MachineSwitched=77 ClipboardAsk=78
ClipboardPush=79 NextMachine=121 Keyboard=122 Mouse=123 ClipboardText=124 ClipboardImage=125
Handshake=126 HandshakeAck=127 Matrix=128 (flags: MatrixSwapFlag=2, MatrixTwoRowFlag=4)
```
### 4.2 Big vs small
Big (64 B) iff type ∈ {Hello, Awake, Heartbeat, Heartbeat_ex, Handshake, HandshakeAck, ClipboardPush, Clipboard, ClipboardAsk, ClipboardImage, ClipboardText, ClipboardDataEnd} **or** `(type & 0x80) == 0x80` (Matrix family). Everything else is small (32 B). Type `0` is invalid ("not set").

## 5. Message frame (message channel, inside `AuthenticatedStream`)
### 5.1 Send (`WriteMessageFrame`)
1. Serialize packet to 32 or 64 bytes.
2. `b[3] = (magic >> 24) & 0xFF; b[2] = (magic >> 16) & 0xFF; b[1] = 0;`
3. `b[1] = (uint8_t)sum(b[2..31])` (bytes 2 through 31 inclusive, mod 256). Big-packet bytes 32–63 are **not** covered.
4. Write all bytes (single `Write`; may span records).
- Before sending via the normal send path: `Id = ++packageId` (atomic; persisted counter `PackageID` seeds it), and if `Src == 0` set `Src = localMachineId`.
### 5.2 Receive (`ReadMessageFrame`)
1. Read exactly 32 bytes (EOF/short → connection ended).
2. If `(b[3] << 24) + (b[2] << 16) != (magic & 0xFFFF0000)` → mark `b[0] = 0xFF` (Invalid).
3. If `b[1] != (uint8_t)sum(b[2..31])` → mark `b[0] = 0xFF`.
4. Zero `b[1], b[2], b[3]`. Parse.
5. If type ∈ {0, Invalid, Error} → protocol error, drop connection.
6. If big: read exactly 32 more bytes into `b[32..63]`.
### 5.3 Frame vectors (magic `0x2F30262C`; hex of full frame after step 5.1)
```
Handshake Id=1 Src=0x11223344 Des=0 Name="PC-ALPHA" (64B):
7e0a302f0100000044332211000000000000000000000000000000000000000050432d414c504841202020202020202020202020202020202020202020202020
Mouse Id=7 Src=0x11223344 Des=0x55667788 X=32767 Y=16384 Wheel=0 dwFlags=0x200 (32B):
7b8a302f070000004433221188776655ff7f0000004000000000000000020000
Keyboard Id=8 Src=0x11223344 Des=0x55667788 wVk=0x41 dwFlags=0x80 (32B):
7a8c302f08000000443322118877665500000000000000004100000080000000
Mouse Id=9 X=-5 Y=3 Wheel=-120 dwFlags=0x20A (32B):
7b58302f090000004433221188776655fbffffff0300000088ffffff0a020000
Matrix|MatrixSwapFlag (0x82) Id=10 Src=1 Des=255 Name="PC-BETA" (64B):
8269302f0a00000001000000ff0000000000000000000000000000000000000050432d4245544120202020202020202020202020202020202020202020202020
```
Tests must check both directions: serialize→exact bytes, and parse→fields (with bytes 1–3 zeroed and Type == byte0). Also: corrupt checksum → Invalid; wrong magic → Invalid.

## 6. Message-connection lifecycle
1. TCP connect (client) / accept (server) on `TCPPort+1`.
2. `AuthenticatedStream::Open(isClient, channel=0)`.
3. **Identification**: each side sends one framed `Handshake` (big) packet with `Src = localMachineId`, `MachineName = localName` (Des 0), then reads one frame. Valid iff `Type == Handshake`, `Src ∉ {0, 255}`, name non-blank; else drop. The peer's `Src` becomes the connection's **pinned machine ID** (later frames may carry other `Src` values; identity stays pinned).
4. Local ID must not be 0/255 (validate before sending).
5. After identification the side sends `Heartbeat_ex` if the local key was freshly generated this session (`GeneratedKey`) else `Heartbeat` (to ALL), and if the peer name equals the currently-desired destination machine name, updates desired destination ID.
6. Main loop: read frames; a frame of type `Error`, `Invalid`, `Handshake` or `HandshakeAck` after identification is a protocol error → drop. Otherwise dispatch (§7).
7. On any error/EOF: close socket, mark connection errored; the runtime reconnects.
- Outbound connect targets: each machine named in the matrix/pool (except self); resolve by `Name2IP` mapping lines (`"<name> <ip>"` per line, `\r\n` separated; policy mappings first then user mappings) else DNS name. Optional `ValidateRemoteMachineIP` / `SameSubnetOnly` filters on the remote address.
- **Duplicate suppression**: receiver keeps a ring of the last **50** processed `Id`s (`QUEUE_SIZE = 50`) and skips a packet whose `Id` is already in the ring. Exempt from the ring (always processed, not recorded): `ClipboardText`, `ClipboardImage`, `Handshake`, `HandshakeAck`. Packets with type `Invalid` or `0` are dropped before the ring.
- Send to `Des`: to the connection whose pinned ID == `Des`; if `Des == 255` (ALL) to every connected peer that is in the machine matrix, optionally except one ID.

## 7. Dispatch semantics (receiver)
| Type | Action |
|---|---|
| Keyboard | If `Des == local` or ALL: inject key (§7.1). |
| Mouse | If `Des == local` or ALL: become active machine; inject (§7.2). |
| NextMachine | Controller-side: switch to machine `(ID)Md.WheelDelta` at universal point (`Md.X`,`Md.Y`). Sender rate-limit: ≥100 ms between sends. |
| Heartbeat / Heartbeat_ex | Add/update sender in machine pool (`Src`, `MachineName`). If `Heartbeat_ex` (or local key was generated): persist key, reply `Heartbeat_ex_l2` to ALL. |
| Heartbeat_ex_l2 | Mark key confirmed (persist); reply `Heartbeat_ex_l3` to ALL. |
| Heartbeat_ex_l3 | Mark key confirmed (persist). |
| Awake | Update pool; if local user idle, nudge to prevent screen saver (`SetThreadExecutionState`/tiny mouse poke). |
| Hello | Reply Heartbeat; update pool. |
| Hi | ignore |
| ByeBye | If `Src` is the current destination → switch back to local; remove `Src` from live pool. |
| Clipboard | Remember `Src` as "machine with big clipboard data" + timestamp (30000 ms window `BIG_CLIPBOARD_DATA_TIMEOUT`). |
| MachineSwitched | If `Des == local` and within 30 s of a Clipboard beat: pull remote clipboard (§8.3). |
| ClipboardAsk | If `Des == local`: connect to `package.MachineName`'s clipboard port as **client** with `ClipboardPush` and send local data (§8). |
| ClipboardText / ClipboardImage | Small clipboard stream (§8.1). |
| HideMouse | Hide local cursor (park), release all keys. |
| Matrix family (`&0x80`) | Matrix update (§10). |
| ClipboardDragDrop*, ExplorerDragDrop, ClipboardCapture, CaptureScreenCommand | Phase 5: parse & ignore safely (drag-drop/screen-capture deferred; see runtime spec). |
| other | ignore |

### 7.1 Keyboard
- Sender (hook): `wVk` = `KBDLLHOOKSTRUCT.vkCode`, `dwFlags` = `KBDLLHOOKSTRUCT.flags` (LLKHF bits: `EXTENDED 0x01`, `INJECTED 0x10`, `ALTDOWN 0x20`, `UP 0x80`).
- Injection: `KEYEVENTF_KEYUP` if `dwFlags & 0x80`; `KEYEVENTF_EXTENDEDKEY` if `dwFlags & 0x01`; `wScan = MapVirtualKeyW(wVk, MAPVK_VK_TO_VSC)`; `wVk = wVk`.
### 7.2 Mouse
- `dwFlags` carries the **window-message id** (`WM_MOUSEMOVE 0x200`, `WM_LBUTTONDOWN 0x201`, `WM_LBUTTONUP 0x202`, `WM_RBUTTONDOWN 0x204`, `WM_RBUTTONUP 0x205`, `WM_MBUTTONDOWN 0x207`, `WM_MBUTTONUP 0x208`, `WM_MOUSEWHEEL 0x20A`, `WM_XBUTTONDOWN 0x20B`, `WM_XBUTTONUP 0x20C`, `WM_MOUSEHWHEEL 0x20E`); `WheelDelta` = wheel delta (signed) or X-button data.
- Absolute mode (default): `X,Y` ∈ [0,65535] universal coordinates relative to the **sender's primary screen**: `X = (px - primary.left) * 65535 / primaryWidth`. Receiver: `SendInput` with `MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK`-less absolute (primary-screen mapping) + `MOVE`, plus the button/wheel flags mapped from `dwFlags`.
- Relative mode: if `|X| >= 100000 && |Y| >= 100000` (`MOVE_MOUSE_RELATIVE = 100000`), the delta is `X ∓ 100000`, `Y ∓ 100000` (subtract toward zero) and is applied as `MOUSEEVENTF_MOVE` relative; for non-move messages under relative encoding the receiver uses its current cursor position.
- `XY_BY_PIXEL = 300000`: switch-location values `> 300000 - 100000` mean "pixel coordinates offset by 300000"; else universal.

## 8. Clipboard
### 8.1 Small clipboard (≤ 1 MiB payload) — in-band on message channel
- Payload: text → see §9; image → PNG bytes.
- Sender splits payload into **48-byte** chunks (`DATA_SIZE = 48`). For each chunk: a big packet (64 B), `Type = ClipboardText` (124) or `ClipboardImage` (125), `Des = ALL`, chunk copied to bytes **16..63** (last chunk: zero-padded; previous-chunk residue must be cleared). Sent to all except self. Then one `ClipboardDataEnd` (76) big packet.
- Receiver: on first ClipboardText/Image, append its bytes 16..63, then keep reading frames from the same connection: Text/Image → append 48 bytes; `ClipboardDataEnd` → done; other types → dispatch normally; abort after **100** unexpected frames. Total assembled size limit: 1 MiB + 48 (reject beyond). Result has trailing zero padding — decoders must tolerate trailing bytes.
### 8.2 Big clipboard / file — bulk channel (`TCPPort`)
- Payload > 1 MiB (or a copied single file ≤ 100 MiB): sender broadcasts `Clipboard` (69) beat to ALL and keeps the data; receivers pull on demand (§8.3).
- Connection: `AuthenticatedStream::Open(channel = 1)`.
- **Clipboard header** (64 bytes, written raw via the stream — **no magic/checksum**, `Id = 0`): `Type = ClipboardPush` (79) if the client will push data else `Clipboard` (69); `PostAction` @16; `Src` = local ID; `MachineName` = local name. Each side writes its header then reads exactly 64 bytes.
  - Vector (Type Clipboard, Src 0x11223344, PostAction 0, "PC-ALPHA"): `450000000000000044332211000000000000000000000000000000000000000050432d414c504841202020202020202020202020202020202020202020202020`
- Accept iff received `Type == Clipboard` or (server side and `Type == ClipboardPush`), `Src ∉ {0,255}`, `Src != local`, name resolves in the machine pool to `Src`, that machine currently has a connected message connection, and (client side) name equals the expected remote name (case-insensitive). Server adopts `clientPush = (Type == ClipboardPush)` and `PostAction` from the client's header.
- Then: the side that **won't** send payload calls `CompleteWriting()` (empty record). The payload sender (client iff `clientPush`, else server) must then read EOF (no extra data) before sending.
- **Data header**: 1024 bytes, UTF-16LE string `"<decimalLength>*<name>"` zero-padded, where name = `text`, `image`, or the source full file path. Error notices use length `0` and a descriptive name (e.g. `0*C:\x\dir - Folder is not supported, zip it first!`, `... not found!`, `... - File too big (greater than 100MB), please drag and drop the file instead!`).
  - Vector: `"5*text"` → first 16 bytes `35002a00740065007800740000000000`, remaining 1008 bytes `00`.
- Payload: exactly `length` raw bytes (text = deflated blob §9, image = PNG, file = file bytes), then `CompleteWriting()`.
- Receiver: read exactly 1024 header bytes; strip `\0`; split on `*`; need ≥2 parts, `length` parse as int64 ≥ 0. Enforce limits: text/image ≤ 1 GiB in memory is **not** acceptable — cap memory payloads at 100 MiB and files at 100 MiB (`MAX_CLIPBOARD_FILE_SIZE = 104857600`). Read exactly `length` bytes, then require EOF (next read returns 0). Only then publish.
- File destination: use the **file name only** of the sent path (reject empty, `.`/`..`, names containing `\ / : * ? " < > |`, reserved device names). `PostAction == Desktop` → `<Desktop>\MouseWithoutBorders\<name>`; otherwise → `<Desktop>\MouseWithoutBorders\ScreenCaptures\<name>` (upstream: `<Desktop>\<BinaryName>\ScreenCaptures\`). Create folders as needed. Write to a temp sibling, rename atomically (`MoveFileExW(MOVEFILE_REPLACE_EXISTING)`) only after full length + EOF verified; delete on failure. On success place the file on the clipboard as a file-drop list (`CF_HDROP`).
### 8.3 Pull flow
- Receiver of a `Clipboard` beat, when the user switches to it (`MachineSwitched`) within 30 s or on explicit paste request, connects as client to the holder's `TCPPort` with `Clipboard` header (`clientPush = false`) and receives.
- If it cannot connect, it may send `ClipboardAsk` (big, `Des = holder`, `MachineName = local`, `PostAction`) on the message channel; the holder connects back as client with `ClipboardPush` and sends.
- Only one clipboard receive at a time (wait up to 3000 ms for the previous to finish, else reject).

## 9. Text clipboard encoding & Deflate
- Text payload string = concatenation of present formats, each `"<TAG><content>" + SEP`, with `SEP = "{4CFF57F7-BEDD-43d5-AE8F-27A61E886F2F}"`, order: `TXT` (CF_UNICODETEXT), `RTF` (Rich Text Format), `HTM` (HTML Format). Encode the whole string **UTF-16LE**, then compress with **raw DEFLATE (RFC 1951, no zlib/gzip header)**.
- Decoding: raw-inflate, decode UTF-16LE, split by SEP removing empty entries; skip parts that are empty after trimming `\0`; part starting (case-insensitive) with `RTF`/`HTM`/`TXT` → that format with content = part[3..]; an untagged part counts as unicode text only if it is the first part.
- Peers (.NET `DeflateStream`) may append trailing garbage/zero bytes after the final block (sender used the full buffer). The inflater must stop at the final block and ignore trailing bytes.
- **Implement in-house** in the lib (no zlib): 
  - `deflate_store()` — emits stored (BTYPE=00) blocks, ≤65535 bytes each, final bit on last (empty input → single final empty stored block `01 00 00 ff ff`). Valid input for any RFC 1951 inflater.
  - `inflate()` — full RFC 1951 decoder (stored, fixed Huffman, dynamic Huffman), output cap (e.g. 100 MiB) and strict bounds checks; returns error on malformed input.
- Vectors to test: `inflate(deflate_store(x)) == x` for 0, 1, 65535, 65536, 200000 bytes; fixed-Huffman vector: `inflate(f3 48 cd c9 c9 07 00)` = `"Hello"`; trailing bytes after final block ignored (`inflate(f3 48 cd c9 c9 07 00 00 00 00)` = `"Hello"`); truncated input → error.

## 10. Machine pool & matrix
- Max **4** machines (`MAX_MACHINE = 4`). Machine ID = random positive int32 generated once (if settings `MachineID == 0`, generate via CSPRNG in `[1, INT32_MAX]` excluding 255) and persisted.
- **Machine pool string** (setting `MachinePool`): comma-separated `name:id` entries, e.g. `":,:,:,:"` (default, 4 empty), `"PC-A:123,PC-B:456,:,:"`. Parse leniently (missing id → 0). Lookup by name is case-insensitive (trimmed). Learning a new name fills the first empty slot; if no slot → reject ("The 5th machine").
- Pool entries carry last-heard time; dead-machine removal after `HEARTBEAT_TIMEOUT = 1500000` ms.
- **Matrix** (`MachineMatrixString`): list of 4 names (slots 1–4); empty string = empty slot. Flags: `MatrixOneRow` (default true; false = 2×2), `MatrixCircle` (wrap; runtime setting, not in the PowerToys JSON — default false).
- Broadcast matrix: for `i = 0..3`: big packet `Type = 0x80 | (circle ? 2 : 0) | (oneRow ? 0 : 4)`, `Src = i+1`, `Des = ALL`, `MachineName = matrix[i]`.
- Receive: if `1 <= Src <= 4`: `matrix[Src-1] = MachineName`; when `Src == 4`: `circle = type & 2`, `oneRow = !(type & 4)`, persist & reconnect clients. Otherwise ignore.
- **Neighbours** (`MoveRight/Left/Up/Down`): one row → right = next non-empty slot to the right; wrap to first non-empty from the left if `circle`; left symmetric; up/down none. Two rows (slots `[0 1 / 2 3]`): right: 0→1, 2→3, with circle 1→0, 3→2; left mirrored; down: 0→2, 1→3, with circle 2→0, 3→1; up mirrored. Empty target slot → no move. Edge detection: `SKIP_PIXELS = 1`, `JUMP_PIXELS = 2`, no repeat jump within 100 ms, optional `BlockMouseAtScreenCorners` (100 px around corners).
- Provide pure functions with unit tests for: pool parse/serialize round-trip, learn/replace, neighbour resolution for all layouts & circle flag, matrix packet encode/decode.

## 11. Pairing-key storage codec
- Runtime mode in Phase 5 is interactive (non-SYSTEM) → upstream uses **Passthrough**: `SecurityKey.value` stores the key **in plaintext**. Implement `PassthroughCodec` (identity) and use it.
- Also implement `DpapiNgCodec` for compatibility/inspection (unit-test round-trip only):
  - Stored format: `"mwb-dpapi:" + "v1:" + Base64(blob)`. Prefix detection is ASCII case-insensitive for `mwb-dpapi:`; decrypt requires exact `mwb-dpapi:v1:` (ordinal).
  - Protect: plaintext = `u8 sidLen` ‖ binary SID of the interactive user ‖ UTF-8 key. `NCryptCreateProtectionDescriptor(L"LOCAL=user", 0, &d)`; `NCryptProtectSecret(d, NCRYPT_SILENT_FLAG (0x40), plaintext, len, nullptr, nullptr, &blob, &blobLen)`; `LocalFree(blob)`; zero plaintext.
  - Unprotect: Base64-decode (reject malformed/empty); validate descriptor: `NCryptUnprotectSecret(&d, NCRYPT_UNPROTECT_NO_DECRYPT (0x1), ...)` + `NCryptGetProtectionDescriptorInfo(d, nullptr, NCRYPT_PROTECTION_INFO_TYPE_DESCRIPTOR_STRING (0x1), &str)` must equal `LOCAL=user` exactly; then `NCryptUnprotectSecret(&d, NCRYPT_SILENT_FLAG, ...)`; require `len > 1 + sidLen`, `p[0] == sidLen`, SID bytes equal (constant-time), UTF-8 strict decode, non-blank, not itself `mwb-dpapi:`.
- If the stored value starts with `mwb-dpapi:` while running in Passthrough mode → **mode mismatch**: key unusable; runtime asks the user to re-enter/re-generate the key (never send it as a pairing key).
- If `SecurityKey` is empty at startup → generate a random key (§2.2), store, and flag `GeneratedKey = true`.

## 12. Session policy
- `IsSessionAllowed(sessionId, activeConsoleSessionId) = sessionId >= 0 && (sessionId == activeConsoleSessionId || allowNonConsole)`.
- `allowNonConsole = optedIn && !serviceMode && !runningAsSystem && desktopName equals "default" (case-insensitive)`; `optedIn` only in **Debug** builds: settings `AllowNonConsoleSessions` or env `POWERTOYS_MWB_ALLOW_NONCONSOLE == "1"`. Release builds: always false.
- Unit-test the truth table (Debug/Release branches via a parameter).

## 13. Settings model (`%LOCALAPPDATA%\Microsoft\PowerToys\MouseWithoutBorders\settings.json`)
Top level: `{"name":"MouseWithoutBorders","version":"1.1","properties":{...}}`. Property names are exact PascalCase below. Wrapped scalars use `{"value": X}`.

| Key | JSON shape | Default |
|---|---|---|
| `SecurityKey` | `{"value": string}` | `""` |
| `UseService` | `{"value": bool}` | false (forced false in tailored) |
| `AllowNonConsoleSessions` | `{"value": bool}` | false |
| `ShowOriginalUI` | `{"value": bool}` | false |
| `WrapMouse` | `{"value": bool}` | true |
| `ShareClipboard` | `{"value": bool}` | true |
| `TransferFile` | `{"value": bool}` | true |
| `HideMouseAtScreenEdge` | `{"value": bool}` | true |
| `DrawMouseCursor` | `{"value": bool}` | true |
| `ValidateRemoteMachineIP` | `{"value": bool}` | false |
| `SameSubnetOnly` | `{"value": bool}` | false |
| `BlockScreenSaverOnOtherMachines` | `{"value": bool}` | true |
| `MoveMouseRelatively` | `{"value": bool}` | false |
| `BlockMouseAtScreenCorners` | `{"value": bool}` | false |
| `ShowClipboardAndNetworkStatusMessages` | `{"value": bool}` | false |
| `MachineMatrixString` | plain JSON array of strings | `[]` |
| `MachinePool` | `{"value": string}` | `":,:,:,:"` |
| `MatrixOneRow` | `{"value": bool}` | true |
| `EasyMouse` | `{"value": int}` (0 Disable, 1 Enable, 2 Ctrl, 3 Shift) | 1 |
| `DisableEasyMouseWhenForegroundWindowIsFullscreen` | `{"value": bool}` | true |
| `EasyMouseFullscreenSwitchBlockExcludedApps` | `{"value": [string]}` | `[]` |
| `MachineID` | `{"value": int}` | 0 |
| `LastX`, `LastY` | `{"value": int}` | 0 |
| `PackageID` | `{"value": int}` | 0 |
| `FirstRun` | `{"value": bool}` | false |
| `HotKeySwitchMachine` | `{"value": int}` | 112 (`0x70`, F1) |
| `ToggleEasyMouseShortcut` | hotkey object | win,ctrl,alt, code 69 (`E`) |
| `LockMachineShortcut` | hotkey object | win,ctrl,alt, code 76 (`L`) |
| `ReconnectShortcut` | hotkey object | win,ctrl,alt, code 82 (`R`) |
| `Switch2AllPCShortcut` | hotkey object | all false, code 0 (unassigned) |
| `TCPPort` | `{"value": int}` | 15100 |
| `DrawMouseEx` | `{"value": bool}` | true |
| `Name2IP` | `{"value": string}` | `""` |
| `FirstCtrlShiftS` | `{"value": bool}` | false |
| `DeviceID` | `{"value": string}` | `""` |

- Hotkey object: `{"win":bool,"ctrl":bool,"alt":bool,"shift":bool,"code":int,"key":string}` (`key` display string optional on read).
- Legacy migration (version `"1.0"`, or any version with legacy keys present): integer keys `HotKeyToggleEasyMouse`, `HotKeyLockMachine`, `HotKeyReconnect`, `HotKeySwitch2AllPC` (`{"value":int}`, value = VK code) convert to hotkey objects: if `0x41 <= value <= 0x5A` (`A`–`Z`) → `ctrl=true, alt=true, win=false, shift=false, code=value`; otherwise → unassigned (all false, code 0). Set version `"1.1"` and drop the legacy keys on save.
- Reader must be tolerant: missing/mistyped keys → defaults, never throw. Writer preserves unknown keys (round-trip) and writes atomically (temp file + `MoveFileExW(MOVEFILE_REPLACE_EXISTING)`).

## 14. Required unit tests (`MouseWithoutBorders.UnitTests`)
1. Key validation table (§2.1); generator: 16 chars, char-class cycle, only allowed chars.
2. `Get24BitHash` vectors (§2.3).
3. PBKDF2/key split, hello bytes, record bytes (§3.4); round-trip over in-memory pipe: client/server open concurrently (two threads), exchange data > 16384 bytes (record split), `CompleteWriting` → EOF.
4. Negative: wrong protocol bytes → UnsupportedProtocolVersion; channel mismatch; same-role mismatch; tampered ciphertext/tag/header → abort and subsequent I/O fails; `len > 16384` rejected; wrong key → key-confirmation failure; peer closes mid-record → error.
5. Packet layout offsets & frame vectors (§5.3); checksum/magic corruption → Invalid; big/small classification for every `PackageType`.
6. Identification: valid Handshake accepted; Src 0/255 or blank name rejected; post-identification Handshake rejected.
7. Duplicate-ID ring (50).
8. Small clipboard chunking/reassembly (incl. exact multiples of 48 and 0-length), 100-unexpected-frames abort.
9. Clipboard header vector, data header vector, header parse (missing `*`, negative/oversize length, non-numeric), path sanitization.
10. Deflate/inflate vectors (§9) and text-format encode/decode round-trip.
11. Machine pool parse/serialize, learn 5th machine rejected, neighbour tables, matrix packet encode/decode.
12. Session policy truth table.
13. Settings: defaults on empty/missing file, round-trip preserves unknown keys, legacy hotkey migration.
14. DPAPI-NG codec round-trip with current user SID; malformed Base64 / wrong prefix / tampered blob rejected.

## Verification (Worker)
Compile only your projects:
```powershell
msbuild src\modules\MouseWithoutBorders\MouseWithoutBordersLib\MouseWithoutBordersLib.vcxproj /p:Configuration=Debug /p:Platform=x64 /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m:1 /nr:false
msbuild src\modules\MouseWithoutBorders\MouseWithoutBorders.UnitTests\MouseWithoutBorders.UnitTests.vcxproj /p:Configuration=Debug /p:Platform=x64 /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m:1 /nr:false
```
Exit code 0, zero warnings. Do not run `vstest.console.exe` or full-solution builds (Orchestrator-only). Report files created and any deviations.
