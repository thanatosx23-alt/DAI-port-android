# Inquisition's executables: the assessment data

The full report DAI Assess 0.5.0 made on the device from both discs, kept as the
reference for the executables' structure. It holds headers, import names and ordinals,
function and exception-handler counts and addresses, and file listings. It has no game
bytes. [`dai-step0-findings.md`](dai-step0-findings.md) is the summary.

## Import gap, now

The report counts 154 imports missing from the inherited runtime. Implemented since, by
a `PPC_FUNC(__imp__...)` in `app/src/main/cpp` or an entry in
`warden_kernel_variables.cc`: **67 of 154**. The bindings are syntax-checked; none has
run, because the runtime needs Phase 1's translated code to start.

| subsystem | missing then | implemented | still missing |
|---|---:|---:|---|
| Network (answers as unplugged) | 43 | 0 | all network: answered as unplugged, not implemented (no online functionality) |
| XAM: profiles, UI, content | 38 | 14 | `XamBackgroundDownloadSetMode`, `XamContentDelete`, `XamContentGetLicenseMask`, `XamContentSetThumbnail`, `XamCreateEnumeratorHandle`, `XamFreeToken`, `XamGetPrivateEnumStructureFromHandle`, `XamGetToken`, `XamInputGetKeystrokeEx`, `XamSessionCreateHandle`, `XamSessionRefObjByHandle`, `XamShowFriendsUI`, `XamShowGamerCardUIForXUID`, `XamShowMarketplaceDownloadItemsUI`, `XamShowMessagesUI`, `XamUserGetDeviceContext`, `XamVoiceClose`, `XamVoiceCreate`, `XamVoiceHeadsetPresent`, `XamVoiceIsActiveProcess`, `XamVoiceSubmitPacket`, `XampXAuthGetTitleBuffer`, `XampXAuthShutdown`, `XampXAuthStartup` |
| Kernel: threads, sync, time | 12 | 12 | - |
| Kernel: runtime library | 11 | 9 | `RtlCaptureContext`, `RtlUnwind` |
| Other | 9 | 4 | `DbgBreakPoint`, `XGetAVPack`, `XMsgCancelIORequest`, `XMsgCompleteIORequest`, `__C_specific_handler` |
| Kernel: files, memory, objects | 8 | 6 | `NtQueueApcThread`, `NtWriteFileGather` |
| Audio | 6 | 0 | `XAudioEnableDucker`, `XAudioGetDuckerAttackTime`, `XAudioGetDuckerHoldTime`, `XAudioGetDuckerLevel`, `XAudioGetDuckerReleaseTime`, `XAudioGetDuckerThreshold` |
| Kernel: I/O | 5 | 5 | - |
| Kernel: executive | 5 | 5 | - |
| Kernel: memory manager | 4 | 4 | - |
| Kernel: objects | 4 | 4 | - |
| Kernel: crypto / keys | 3 | 1 | `XeKeysConsolePrivateKeySign`, `XeKeysConsoleSignatureVerification` |
| Video driver / GPU | 3 | 3 | - |
| Audio decoder | 2 | 0 | `XMASetInputBuffer0`, `XMASetInputBuffer1` |
| XAM notifications | 1 | 0 | `XNotifyPositionUI` |

Regenerate the table and count after implementing imports:
`python3 tools/dai/import_gap_status.py`.

## The report, as the app wrote it

Made on the device by the DAI assessment app 0.5.0 (docs/DAI-PLAN.md, step 0). Structure only: no game content.

### Dragon Age - Inquisition (World) (En,Fr,De,Es,It,Pl,Ru) (Disc 2).iso

- disc image, 8.14 GiB; game partition at 0x2080000
- 272 files, 6.86 GiB
- engine markers: Frostbite (.sb .toc)

| type | files | size |
|---|---:|---:|
| `.sb` | 57 | 6.69 GiB |
| `.xex` | 28 | 97.0 MiB |
| `(none)` | 7 | 67.9 MiB |
| `.xzp` | 115 | 3.6 MiB |
| `.lex` | 4 | 3.4 MiB |
| `.toc` | 58 | 1.6 MiB |
| `.xtt` | 1 | 1.3 MiB |
| `.manifest` | 1 | 31.1 KiB |
| `.dat` | 1 | 8 B |

Largest files:

- `Data/Xenon/loc/en.sb` 1.71 GiB
- `Data/Xenon/locfacefx/en.sb` 462.2 MiB
- `Data/Xenon/da3/layouts/inquisitorbase2/mainbase/mainbase.sb` 439.1 MiB
- `Data/Xenon/da3/layouts/ferelden/ferelden_wilderness_main/ferelden_wilderness_main.sb` 277.8 MiB
- `Data/Xenon/da3/layouts/ferelden/red_redcliffe_castle/red_redcliffe_castle.sb` 241.8 MiB
- `Data/Xenon/da3/layouts/thedales/thedales_highlands/thedales_highlands.sb` 238.0 MiB
- `Data/Xenon/da3/layouts/thedales/thedales_plains/thedales_plains/thedales_plains.sb` 232.2 MiB
- `Data/Xenon/da3/layouts/valroyeaux/val_seekerfortress/val_seekerfortress.sb` 210.6 MiB
- `Data/Xenon/da3/layouts/thedales/ham_winter_palace/ham_winter_palace.sb` 204.9 MiB
- `Data/Xenon/da3/layouts/thewesternapproach/ada_adamantfortress/ada_adamantfortress.sb` 196.4 MiB
- `Data/Xenon/da3/layouts/ferelden/fer_wilderness_010/fer_wilderness_010.sb` 171.2 MiB
- `Data/Xenon/da3/layouts/arborwilds/arborwilds_main/arborwilds_main.sb` 163.7 MiB

#### The game's imports

Launcher and title modules together, each import once: Default.xex + DA3.Main.xex + DA3.Splash.xex + Engine.BuildInfo.xex.
- functions: **127945** in .pdata (169 with exception handlers), spanning 25.3 MiB of 27.8 MiB code (91.1%); 19435 call targets outside them; largest 47.0 KiB
- exception handlers: `__C_specific_handler` 149, `in the image` 20
  - `__C_specific_handler`: 149 functions, 162 scopes: 61 `__except` (0 constant filters, 61 filter functions, 61 jumping inside their function), 101 `__finally`
  - C++ (FuncInfo): 11 functions, 0 try blocks; other handlers: 9

**Import gap:** 335 imports (322 functions, 13 variables), 181 implemented by the inherited runtime, 154 missing.

##### Network (answers as unplugged) (43)

- `NetDll_WSARecv` (xam.xex 0013)
- `NetDll_WSARecvFrom` (xam.xex 0015)
- `NetDll_XHttpCloseHandle` (xam.xex 00CC)
- `NetDll_XHttpConnect` (xam.xex 00CD)
- `NetDll_XHttpDoWork` (xam.xex 00D8)
- `NetDll_XHttpOpen` (xam.xex 00CB)
- `NetDll_XHttpOpenRequest` (xam.xex 00CF)
- `NetDll_XHttpQueryHeaders` (xam.xex 00D3)
- `NetDll_XHttpReadData` (xam.xex 00D4)
- `NetDll_XHttpReceiveResponse` (xam.xex 00D2)
- `NetDll_XHttpSendRequest` (xam.xex 00D1)
- `NetDll_XHttpSetOption` (xam.xex 00D7)
- `NetDll_XHttpSetStatusCallback` (xam.xex 00CE)
- `NetDll_XHttpShutdown` (xam.xex 00CA)
- `NetDll_XHttpStartup` (xam.xex 00C9)
- `NetDll_XHttpWriteData` (xam.xex 00D5)
- `NetDll_XNetConnect` (xam.xex 0041)
- `NetDll_XNetCreateKey` (xam.xex 0036)
- `NetDll_XNetQosListen` (xam.xex 0045)
- `NetDll_XNetQosLookup` (xam.xex 0046)
- `NetDll_XNetRegisterKey` (xam.xex 0037)
- `NetDll_XNetServerToInAddr` (xam.xex 003A)
- `NetDll_XNetUnregisterInAddr` (xam.xex 003F)
- `NetDll_XNetUnregisterKey` (xam.xex 0038)
- `NetDll_XNetXnAddrToInAddr` (xam.xex 0039)
- `NetDll_XnpLogonGetStatus` (xam.xex 0070)
- `NetDll___WSAFDIsSet` (xam.xex 0022)
- `NetDll_accept` (xam.xex 000E)
- `NetDll_bind` (xam.xex 000B)
- `NetDll_closesocket` (xam.xex 0004)
- `NetDll_connect` (xam.xex 000C)
- `NetDll_getpeername` (xam.xex 000A)
- `NetDll_getsockname` (xam.xex 0009)
- `NetDll_getsockopt` (xam.xex 0008)
- `NetDll_ioctlsocket` (xam.xex 0006)
- `NetDll_listen` (xam.xex 000D)
- `NetDll_recv` (xam.xex 0012)
- `NetDll_recvfrom` (xam.xex 0014)
- `NetDll_select` (xam.xex 000F)
- `NetDll_send` (xam.xex 0016)
- `NetDll_sendto` (xam.xex 0018)
- `NetDll_setsockopt` (xam.xex 0007)
- `NetDll_shutdown` (xam.xex 0005)

##### XAM: profiles, UI, content (38)

- `XamAlloc` (xam.xex 01EA)
- `XamBackgroundDownloadSetMode` (xam.xex 09C4)
- `XamContentDelete` (xam.xex 025B)
- `XamContentGetLicenseMask` (xam.xex 0266)
- `XamContentResolve` (xam.xex 0268)
- `XamContentSetThumbnail` (xam.xex 0260)
- `XamCreateEnumeratorHandle` (xam.xex 024E)
- `XamFree` (xam.xex 01EC)
- `XamFreeToken` (xam.xex 04BF)
- `XamGetExecutionId` (xam.xex 0280)
- `XamGetLanguage` (xam.xex 03D2)
- `XamGetLocaleEx` (xam.xex 05D7)
- `XamGetOverlappedResult` (xam.xex 01FB)
- `XamGetPrivateEnumStructureFromHandle` (xam.xex 024F)
- `XamGetToken` (xam.xex 04BE)
- `XamInputGetKeystrokeEx` (xam.xex 0198)
- `XamLoaderGetLaunchData` (xam.xex 01A8)
- `XamLoaderSetLaunchData` (xam.xex 01A6)
- `XamSessionCreateHandle` (xam.xex 0316)
- `XamSessionRefObjByHandle` (xam.xex 0317)
- `XamShowFriendsUI` (xam.xex 02BF)
- `XamShowGamerCardUIForXUID` (xam.xex 02D5)
- `XamShowMarketplaceDownloadItemsUI` (xam.xex 02E7)
- `XamShowMessagesUI` (xam.xex 02C0)
- `XamSwapCancel` (xam.xex 0A2A)
- `XamSwapDisc` (xam.xex 0A28)
- `XamTaskCloseHandle` (xam.xex 01B1)
- `XamTaskSchedule` (xam.xex 01AF)
- `XamTaskShouldExit` (xam.xex 01B3)
- `XamUserGetDeviceContext` (xam.xex 0208)
- `XamVoiceClose` (xam.xex 030F)
- `XamVoiceCreate` (xam.xex 030C)
- `XamVoiceHeadsetPresent` (xam.xex 030D)
- `XamVoiceIsActiveProcess` (xam.xex 0497)
- `XamVoiceSubmitPacket` (xam.xex 030E)
- `XampXAuthGetTitleBuffer` (xam.xex 04EE)
- `XampXAuthShutdown` (xam.xex 04BD)
- `XampXAuthStartup` (xam.xex 04BC)

##### Kernel: threads, sync, time (12)

- `KeBugCheck` (xboxkrnl.exe 0052)
- `KeBugCheckEx` (xboxkrnl.exe 0053)
- `KeEnableFpuExceptions` (xboxkrnl.exe 005D)
- `KeEnterCriticalRegion` (xboxkrnl.exe 005F)
- `KeInitializeDpc` (xboxkrnl.exe 006F)
- `KeInsertQueueDpc` (xboxkrnl.exe 007B)
- `KeLeaveCriticalRegion` (xboxkrnl.exe 007D)
- `KeLockL2` (xboxkrnl.exe 006B)
- `KeQueryBasePriorityThread` (xboxkrnl.exe 0081)
- `KeSetBasePriorityThread` (xboxkrnl.exe 0099)
- `KeSetCurrentProcessType` (xboxkrnl.exe 009A)
- `KeUnlockL2` (xboxkrnl.exe 006C)

##### Kernel: runtime library (11)

- `RtlCaptureContext` (xboxkrnl.exe 0119)
- `RtlCompareMemoryUlong` (xboxkrnl.exe 011B)
- `RtlCompareStringN` (xboxkrnl.exe 011D)
- `RtlFreeAnsiString` (xboxkrnl.exe 0127)
- `RtlImageXexHeaderField` (xboxkrnl.exe 012B)
- `RtlInitUnicodeString` (xboxkrnl.exe 012D)
- `RtlMultiByteToUnicodeN` (xboxkrnl.exe 0133)
- `RtlUnicodeStringToAnsiString` (xboxkrnl.exe 0142)
- `RtlUnicodeToMultiByteN` (xboxkrnl.exe 0143)
- `RtlUnwind` (xboxkrnl.exe 0147)
- `RtlUpcaseUnicodeChar` (xboxkrnl.exe 0149)

##### Other (9)

- `DbgBreakPoint` (xboxkrnl.exe 0001)
- `KiApcNormalRoutineNop` (xboxkrnl.exe 01DF)
- `XGetAVPack` (xam.xex 03CB)
- `XMsgCancelIORequest` (xam.xex 01F8)
- `XMsgCompleteIORequest` (xam.xex 01F5)
- `__C_specific_handler` (xboxkrnl.exe 01A5)
- `_snprintf` (xboxkrnl.exe 013A)
- `_vsnprintf` (xboxkrnl.exe 014D)
- `sprintf` (xboxkrnl.exe 013B)

##### Kernel: files, memory, objects (8)

- `NtCancelTimer` (xboxkrnl.exe 00CD)
- `NtCreateTimer` (xboxkrnl.exe 00D7)
- `NtDeviceIoControlFile` (xboxkrnl.exe 00D9)
- `NtDuplicateObject` (xboxkrnl.exe 00DA)
- `NtQueryVirtualMemory` (xboxkrnl.exe 00EE)
- `NtQueueApcThread` (xboxkrnl.exe 00E3)
- `NtSetTimerEx` (xboxkrnl.exe 00FA)
- `NtWriteFileGather` (xboxkrnl.exe 0100)

##### Audio (6)

- `XAudioEnableDucker` (xboxkrnl.exe 034D)
- `XAudioGetDuckerAttackTime` (xboxkrnl.exe 0353)
- `XAudioGetDuckerHoldTime` (xboxkrnl.exe 0357)
- `XAudioGetDuckerLevel` (xboxkrnl.exe 0350)
- `XAudioGetDuckerReleaseTime` (xboxkrnl.exe 0355)
- `XAudioGetDuckerThreshold` (xboxkrnl.exe 0351)

##### Kernel: I/O (5)

- `IoCheckShareAccess` (xboxkrnl.exe 0034)
- `IoCompleteRequest` (xboxkrnl.exe 0035)
- `IoInvalidDeviceRequest` (xboxkrnl.exe 0041)
- `IoRemoveShareAccess` (xboxkrnl.exe 0045)
- `IoSetShareAccess` (xboxkrnl.exe 0047)

##### Kernel: executive (5)

- `ExAllocatePool` (xboxkrnl.exe 0009)
- `ExAllocatePoolTypeWithTag` (xboxkrnl.exe 000B)
- `ExEventObjectType` (xboxkrnl.exe 000E, variable)
- `ExFreePool` (xboxkrnl.exe 000F)
- `ExRegisterTitleTerminateNotification` (xboxkrnl.exe 0015)

##### Kernel: memory manager (4)

- `MmFreePhysicalMemory` (xboxkrnl.exe 00BD)
- `MmMapIoSpace` (xboxkrnl.exe 00C2)
- `MmQueryAddressProtect` (xboxkrnl.exe 00C4)
- `MmQueryAllocationSize` (xboxkrnl.exe 00C5)

##### Kernel: objects (4)

- `ObCreateSymbolicLink` (xboxkrnl.exe 0103)
- `ObDeleteSymbolicLink` (xboxkrnl.exe 0104)
- `ObIsTitleObject` (xboxkrnl.exe 0109)
- `ObReferenceObject` (xboxkrnl.exe 010F)

##### Kernel: crypto / keys (3)

- `XeCryptSha` (xboxkrnl.exe 0192)
- `XeKeysConsolePrivateKeySign` (xboxkrnl.exe 0256)
- `XeKeysConsoleSignatureVerification` (xboxkrnl.exe 0257)

##### Video driver / GPU (3)

- `VdCallGraphicsNotificationRoutines` (xboxkrnl.exe 01B1)
- `VdEnableDisableClockGating` (xboxkrnl.exe 01B4)
- `VdSetDisplayModeOverride` (xboxkrnl.exe 01D4)

##### Audio decoder (2)

- `XMASetInputBuffer0` (xboxkrnl.exe 0232)
- `XMASetInputBuffer1` (xboxkrnl.exe 0233)

##### XAM notifications (1)

- `XNotifyPositionUI` (xam.xex 028C)

#### `Default.xex` (424.0 KiB, launcher)

- title 45410997, media 4C274E0C, version 0.0.0.14 (base 0.0.0.14), disc 2 of 2
- original PE name `DA3.Launcher.exe`
- image base 0x82000000, entry 0x82010448, size 640.0 KiB
- encryption normal (AES-128-CBC); compression normal (LZX), window 0x8000
- TLS 64 slots, 0 bytes
- static libraries (XDK): XAPILIB 2.0.21256.0; XBOXKRNL 2.0.21256.0; LIBCPMT 2.0.11886.0; LINK 10.0.11886.0; C2 16.0.11886.0; C1 16.0.11886.0;
- imports from xam.xex 2.0.21256.0 (min 2.0.16537.0): 24 records
- imports from xboxkrnl.exe 2.0.21256.0 (min 2.0.16537.0): 102 records
- loaded in 18 ms (8 blocks)
- functions: **233** in .pdata (22 with exception handlers), spanning 49.8 KiB of 56.6 KiB code (87.9%); 114 call targets outside them; largest 2.8 KiB
- exception handlers: `__C_specific_handler` 21, `in the image` 1
  - `__C_specific_handler`: 21 functions, 24 scopes: 7 `__except` (0 constant filters, 7 filter functions, 7 jumping inside their function), 17 `__finally`
  - C++ (FuncInfo): 0 functions, 0 try blocks; other handlers: 1
  - `82010448` __C_specific_handler, data `82003A60`; [82010464-820105F0) filter 82010600 -> 820105FC
  - `82012420` __C_specific_handler, data `82003A78`; [82012488-820124A8) filter 820129DC -> 820124B8
  - `820129F0` __C_specific_handler, data `82003A90`; [82012A88-82013258) finally 82013270
  - `820132E8` __C_specific_handler, data `82003AA8`; [8201336C-8201354C) finally 82013564
  - `820135E0` __C_specific_handler, data `82003AC0`; [82013C5C-82013C7C) filter 82013EB0 -> 82013C8C; [820136FC-82013DF4) filter 82013E8C -> 82013E04; [820136D4-82013E10) finally 82013E28
  - `82017E10` in the image, data `4E800020`
  - `82017FC8` __C_specific_handler, data `82003AF8`; [82017FF0-82018104) finally 8201812C
  - `820192D8` __C_specific_handler, data `82003B10`; [820192F4-820193A4) finally 820193BC
- imports: 65, 12 missing (listed under the game's imports)

#### `DA3.Main.xex` (11.0 MiB, title module)

- title 45410997, media 4C274E0C, version 0.0.0.14 (base 0.0.0.14), disc 2 of 2
- original PE name `DA3.Main.dll`
- image base 0x83000000, entry 0x844F0330, size 31.1 MiB
- encryption normal (AES-128-CBC); compression normal (LZX), window 0x8000
- static libraries (XDK): XAPILIB 2.0.21256.0; XBOXKRNL 2.0.21256.0; XONLINE 2.0.21256.0; XNET 2.0.21256.0; LIBCPMT 2.0.11886.0; XGRAPHC 2.0.21256.0; D3D9 2.0.21256.0; D3DX9 2.0.21256.0; XAUDIO2 2.0.21256.0; XAPOBA 2.0.21256.0; XMCORE 2.0.21256.0; MDISC 2.0.21256.0; XMP 2.0.21256.0; XHTTP 2.0.21256.0; XAUTH 2.0.21256.0; XHV2 2.0.21256.0; XPARTY 2.0.21256.0; LINK 10.0.11886.0; C2 16.0.11886.0; C1 16.0.11886.0;
- imports from xam.xex 2.0.21256.0 (min 2.0.16537.0): 274 records
- imports from xboxkrnl.exe 2.0.21256.0 (min 2.0.16537.0): 359 records
- loaded in 255 ms (195 blocks)
- functions: **121460** in .pdata (79 with exception handlers), spanning 21.7 MiB of 24.0 MiB code (90.5%); 17872 call targets outside them; largest 40.5 KiB
- exception handlers: `__C_specific_handler` 64, `in the image` 15
  - `__C_specific_handler`: 64 functions, 68 scopes: 20 `__except` (0 constant filters, 20 filter functions, 20 jumping inside their function), 48 `__finally`
  - C++ (FuncInfo): 11 functions, 0 try blocks; other handlers: 4
  - `833B9830` __C_specific_handler, data `832B8090`; [833B9898-833B98B8) filter 833B9DEC -> 833B98C8
  - `833B9E00` __C_specific_handler, data `832B80A8`; [833B9E98-833BA668) finally 833BA680
  - `833BA6F8` __C_specific_handler, data `832B80C0`; [833BA77C-833BA95C) finally 833BA974
  - `833BADC0` __C_specific_handler, data `832B80D8`; [833BAF88-833BB030) filter 833BB12C -> 833BB040; [833BAF20-833BB07C) finally 833BB09C
  - `83530088` __C_specific_handler, data `832B8100`; [835300C8-835300E0) filter 83530100 -> 835300EC
  - `83BDE5D0` __C_specific_handler, data `832B8118`; [83BDE64C-83BDE664) filter 83BDE688 -> 83BDE670
  - `844EDE50` in the image, data `83191980`; 0 try blocks
  - `844EDF10` in the image, data `831919C8`; 0 try blocks
- imports: 323, 148 missing (listed under the game's imports)

#### `DA3.Splash.xex` (13.7 MiB, title module)

- title 45410997, media 4C274E0C, version 0.0.0.14 (base 0.0.0.14), disc 2 of 2
- original PE name `DA3.Splash.dll`
- image base 0x88000000, entry 0x88EB40A0, size 17.0 MiB
- encryption normal (AES-128-CBC); compression normal (LZX), window 0x8000
- static libraries (XDK): D3D9 2.0.21256.0; D3DX9 2.0.21256.0; XAPILIB 2.0.21256.0; XBOXKRNL 2.0.21256.0; XAUDIO2 2.0.21256.0; XAPOBA 2.0.21256.0; XMCORE 2.0.21256.0; MDISC 2.0.21256.0; XONLINE 2.0.21256.0; XNET 2.0.21256.0; XMP 2.0.21256.0; LIBCPMT 2.0.11886.0; XGRAPHC 2.0.21256.0; LINK 10.0.11886.0; C2 16.0.11886.0; C1 16.0.11886.0;
- imports from xam.xex 2.0.21256.0 (min 2.0.16537.0): 52 records
- imports from xboxkrnl.exe 2.0.21256.0 (min 2.0.16537.0): 256 records
- loaded in 202 ms (241 blocks)
- functions: **6193** in .pdata (58 with exception handlers), spanning 3.6 MiB of 3.7 MiB code (95.0%); 1410 call targets outside them; largest 47.0 KiB
- exception handlers: `__C_specific_handler` 55, `in the image` 3
  - `__C_specific_handler`: 55 functions, 61 scopes: 30 `__except` (0 constant filters, 30 filter functions, 30 jumping inside their function), 31 `__finally`
  - C++ (FuncInfo): 0 functions, 0 try blocks; other handlers: 3
  - `88CE4710` __C_specific_handler, data `88C6C808`; [88CE52DC-88CE52FC) filter 88CE5664 -> 88CE530C
  - `88D83570` __C_specific_handler, data `88C6C820`; [88D83598-88D835B8) filter 88D835CC -> 88D835C4
  - `88D85110` __C_specific_handler, data `88C6C838`; [88D85178-88D85198) filter 88D856CC -> 88D851A8
  - `88D856E0` __C_specific_handler, data `88C6C850`; [88D85778-88D85F48) finally 88D85F60
  - `88D85FD8` __C_specific_handler, data `88C6C868`; [88D8605C-88D8623C) finally 88D86254
  - `88D862D0` __C_specific_handler, data `88C6C880`; [88D8694C-88D8696C) filter 88D86BA0 -> 88D8697C; [88D863EC-88D86AE4) filter 88D86B7C -> 88D86AF4; [88D863C4-88D86B00) finally 88D86B18
  - `88D874F0` __C_specific_handler, data `88C6C8B8`; [88D87518-88D87520) filter 88D87564 -> 88D87530
  - `88DA0B60` __C_specific_handler, data `88C6C8D0`; [88DA0B84-88DA0BA0) filter 88DA0BC0 -> 88DA0BA0
- imports: 160, 47 missing (listed under the game's imports)

#### `Engine.BuildInfo.xex` (400.0 KiB, title module)

- title 45410997, media 4C274E0C, version 0.0.0.14 (base 0.0.0.14), disc 2 of 2
- original PE name `Engine.BuildInfo.dll`
- image base 0x8B000000, entry 0x8B0103D0, size 640.0 KiB
- encryption normal (AES-128-CBC); compression normal (LZX), window 0x8000
- static libraries (XDK): LIBCMT 2.0.11886.0; XAPILIB 2.0.21256.0; XBOXKRNL 2.0.21256.0; LINK 10.0.11886.0; C2 16.0.11886.0; C1 16.0.11886.0;
- imports from xboxkrnl.exe 2.0.21256.0 (min 2.0.16537.0): 68 records
- loaded in 6 ms (7 blocks)
- functions: **59** in .pdata (10 with exception handlers), spanning 14.8 KiB of 17.9 KiB code (82.7%); 39 call targets outside them; largest 2.1 KiB
- exception handlers: `__C_specific_handler` 9, `in the image` 1
  - `__C_specific_handler`: 9 functions, 9 scopes: 4 `__except` (0 constant filters, 4 filter functions, 4 jumping inside their function), 5 `__finally`
  - C++ (FuncInfo): 0 functions, 0 try blocks; other handlers: 1
  - `8B0100D8` __C_specific_handler, data `8B000F40`; [8B0101B4-8B0101F4) finally 8B010204
  - `8B010278` __C_specific_handler, data `8B000F58`; [8B0102C8-8B010378) filter 8B0103A0 -> 8B010388
  - `8B0107E8` __C_specific_handler, data `8B000F70`; [8B010810-8B010924) finally 8B01094C
  - `8B010C50` in the image, data `4E800020`
  - `8B010E10` __C_specific_handler, data `8B000F88`; [8B010E30-8B010E3C) filter 8B010E80 -> 8B010E4C
  - `8B010F30` __C_specific_handler, data `8B000FA0`; [8B010FC0-8B01100C) finally 8B011024
  - `8B0111B0` __C_specific_handler, data `8B000FB8`; [8B0111DC-8B0111E4) filter 8B0111FC -> 8B0111F0
  - `8B0131B8` __C_specific_handler, data `8B000FD0`; [8B013220-8B013240) filter 8B013774 -> 8B013250
- imports: 35, 10 missing (listed under the game's imports)

#### Console system update (24 executables)

`$SystemUpdate/` holds the Xbox 360 dashboard update that ships on game discs. It is not part of the game and is not assessed; headers only.

| file | size | PE name | version |
|---|---:|---|---|
| `AvatarEditor.xex` | 17.5 MiB | AvatarEditor.exe | 2.0.16537.0 |
| `BiometricSetup.xex` | 5.5 MiB | BiometricSetup.exe | 2.0.16537.0 |
| `dash.ExtraAVCodecs.xex` | 3.3 MiB | dash.ExtraAVCodecs.dll | 2.0.16537.0 |
| `dash.ExtraAVCodecs2.xex` | 484.0 KiB | dash.ExtraAVCodecs2.dll | 2.0.16537.0 |
| `dash.natalpregame.xex` | 580.0 KiB | dash.natalpregame.dll | 2.0.16537.0 |
| `Dash.Search.xex` | 744.0 KiB | Dash.Search.dll | 2.0.16537.0 |
| `dash.xex` | 14.9 MiB | dash.exe | 2.0.16537.0 |
| `dashnui.xex` | 3.1 MiB | dashnui.dll | 2.0.16537.0 |
| `Guide.AccountRecovery.xex` | 936.0 KiB | Guide.AccountRecovery.dll | 2.0.16537.0 |
| `Guide.AvatarMiniCreator.xex` | 484.0 KiB | Guide.AvatarMiniCreator.dll | 2.0.16537.0 |
| `Guide.CSVTrans.xex` | 100.0 KiB | Guide.CSVTrans.dll | 2.0.16537.0 |
| `Guide.Fitness.xex` | 196.0 KiB | Guide.Fitness.dll | 2.0.16537.0 |
| `Guide.NuiTroubleshooter.xex` | 712.0 KiB | Guide.NuiTroubleshooter.dll | 2.0.16537.0 |
| `Guide.TFA.xex` | 712.0 KiB | Guide.TFA.dll | 2.0.16537.0 |
| `natalsu.xex` | 68.0 KiB | natalsu.dll | 2.0.16537.0 |
| `nuihud.xex` | 68.0 KiB | nuihud.dll | 2.0.16537.0 |
| `Title.Zune.xex` | 20.0 MiB | Title.Zune.exe | 2.0.16537.0 |
| `Xam.Community.xex` | 328.0 KiB | Xam.Community.dll | 2.0.16537.0 |
| `Xam.WordRegister.xex` | 68.0 KiB | Xam.WordRegister.dll | 2.0.16537.0 |
| `XimeDic.xex` | 644.0 KiB | ? | 2.0.16537.0 |
| `XimeDic_CHS.xex` | 68.0 KiB | ? | 2.0.16537.0 |
| `XimeDicCh.xex` | 164.0 KiB | ? | 2.0.16537.0 |
| `ximedicex.xex` | 420.0 KiB | ? | 2.0.16537.0 |
| `Xna_TitleLauncher.xex` | 500.0 KiB | Xna_TitleLauncher.exe | 3.2.1.0 |

### Dragon Age - Inquisition (World) (En,Fr,De,Es,It,Pl,Ru) (Disc 1).iso

- disc image, 8.14 GiB; game partition at 0x2080000
- 161 files, 6.94 GiB
- engine markers: Frostbite (.toc)

| type | files | size |
|---|---:|---:|
| `(none)` | 10 | 6.84 GiB |
| `.xex` | 28 | 97.0 MiB |
| `.xzp` | 115 | 3.6 MiB |
| `.lex` | 4 | 3.4 MiB |
| `.xtt` | 1 | 1.3 MiB |
| `.manifest` | 1 | 31.1 KiB |
| `.toc` | 1 | 6.6 KiB |
| `.dat` | 1 | 8 B |

Largest files:

- `Content/0000000000000000/45410997/00000002/4541099700000001` 1.89 GiB
- `Content/0000000000000000/45410997/00000002/4541099700000002` 1.75 GiB
- `Content/0000000000000000/45410997/00000002/4541099700000000` 1.72 GiB
- `Content/0000000000000000/45410997/00000002/4541099700000003` 1.41 GiB
- `$SystemUpdate/FFFE07DF00000008` 31.5 MiB
- `$SystemUpdate/Title.Zune.xex` 20.0 MiB
- `$SystemUpdate/AvatarEditor.xex` 17.5 MiB
- `$SystemUpdate/FFFE07DF00000002` 15.3 MiB
- `$SystemUpdate/dash.xex` 14.9 MiB
- `DA3.Splash.xex` 13.7 MiB
- `$SystemUpdate/su20076000_00000000` 11.2 MiB
- `DA3.Main.xex` 11.0 MiB

#### Content packages (4)

| file | size | format | content type | title | name | files |
|---|---:|---|---|---|---|---:|
| `4541099700000000` | 1.72 GiB | PIRS STFS | marketplace content | 45410997 | Dragon Age™: Inquisition - 1 | 19 |
| `4541099700000001` | 1.89 GiB | PIRS STFS | marketplace content | 45410997 | Dragon Age™: Inquisition - 2 | 12 |
| `4541099700000002` | 1.75 GiB | PIRS STFS | marketplace content | 45410997 | Dragon Age™: Inquisition - 3 | 6 |
| `4541099700000003` | 1.41 GiB | PIRS STFS | marketplace content | 45410997 | Dragon Age™: Inquisition - 4 | 68 |

##### `4541099700000000`: 19 files, 1.71 GiB; Frostbite (.cat .sb .toc)

| type | files | size |
|---|---:|---:|
| `.sb` | 8 | 1.71 GiB |
| `.toc` | 8 | 775.0 KiB |
| `.mft` | 1 | 64 B |
| `.cat` | 1 | 16 B |
| `.dat` | 1 | 8 B |

Largest:

- `Data/Xenon/chunks0.sb` 1.45 GiB
- `Data/Xenon/creatures.sb` 130.2 MiB
- `Data/Xenon/chargen.sb` 50.5 MiB
- `Data/Xenon/creatures_02.sb` 34.1 MiB
- `Data/Xenon/creatures_01.sb` 27.8 MiB
- `Data/Xenon/creatures_00.sb` 27.3 MiB
- `Data/Xenon/chargennpc.sb` 3.0 MiB
- `Data/Xenon/baseappearances.sb` 744.8 KiB

##### `4541099700000001`: 12 files, 1.88 GiB; Frostbite (.sb .toc)

| type | files | size |
|---|---:|---:|
| `.sb` | 5 | 1.88 GiB |
| `.toc` | 5 | 1.0 MiB |
| `.mft` | 1 | 64 B |
| `.dat` | 1 | 8 B |

Largest:

- `Data/Xenon/chunks1.sb` 1.34 GiB
- `Data/Xenon/itemappearances.sb` 472.9 MiB
- `Data/Xenon/itemappearances_00.sb` 46.4 MiB
- `Data/Xenon/abilities.sb` 19.3 MiB
- `Data/Xenon/ambientencounters.sb` 8.1 MiB
- `Data/Xenon/chunks1.toc` 736.4 KiB
- `Data/Xenon/itemappearances.toc` 283.3 KiB
- `Data/Xenon/itemappearances_00.toc` 34.3 KiB

##### `4541099700000002`: 6 files, 1.74 GiB; Frostbite (.sb .toc)

| type | files | size |
|---|---:|---:|
| `.sb` | 2 | 1.74 GiB |
| `.toc` | 2 | 1.5 MiB |
| `.mft` | 1 | 64 B |
| `.dat` | 1 | 8 B |

Largest:

- `Data/Xenon/chunks2.sb` 1.29 GiB
- `Data/Xenon/locfacefx/en.sb` 462.2 MiB
- `Data/Xenon/locfacefx/en.toc` 835.4 KiB
- `Data/Xenon/chunks2.toc` 742.5 KiB
- `package.mft` 64 B
- `install.dat` 8 B

##### `4541099700000003`: 68 files, 1.40 GiB; Frostbite (.sb .toc)

| type | files | size |
|---|---:|---:|
| `.sb` | 33 | 1.40 GiB |
| `.toc` | 33 | 613.9 KiB |
| `.mft` | 1 | 64 B |
| `.dat` | 1 | 8 B |

Largest:

- `Data/Xenon/da3/layouts/frostbackmountains/frostbackmountains/frostbackmountains.sb` 202.7 MiB
- `Data/Xenon/da3/layouts/frostbackmountains/frostbackmountains/frostbackmountains_launch.sb` 179.0 MiB
- `Data/Xenon/da3/layouts/thematiclevels/the_stormcoast_540/the_stormcoast_540.sb` 142.8 MiB
- `Data/Xenon/da3/layouts/thematiclevels/the_desertruins_510/the_desertruins_510.sb` 113.5 MiB
- `Data/Xenon/da3/layouts/frostbackmountains/finale/finale.sb` 85.1 MiB
- `Data/Xenon/da3/layouts/thematiclevels/the_bog_530/the_bog_530.sb` 82.2 MiB
- `Data/Xenon/propsets_02.sb` 72.1 MiB
- `Data/Xenon/da3/layouts/thematiclevels/the_waterruins_520/the_waterruins_520.sb` 69.6 MiB

Its executables are the same as on Dragon Age - Inquisition (World) (En,Fr,De,Es,It,Pl,Ru) (Disc 2).iso (names, sizes, versions and image layout; this disc's launcher says media 4955B754, disc 1 of 2).
