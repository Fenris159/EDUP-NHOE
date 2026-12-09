# EDUP-NHOE Companion Event Bridge (`edup-nhoe-events.bin`)

EDUP-NHOE can publish fire-and-forget raw and semantic Wwise event triggers into a small **file-backed memory-mapped ring buffer** (`edup-nhoe-events.bin`, 16,448 bytes) in Elite Dangerous's Saved Games / Journal directory.

Because it is **file-backed** rather than an anonymous Windows named section, the exact same binary file can be mapped read-only via .NET's `MemoryMappedFile.CreateFromFile(...)` from:
- **Windows** native apps (e.g. SrvSurvey-XP), and
- **Linux** native apps (e.g. SrvSurvey-XP on Avalonia) reading the Proton prefix's `Saved Games/Frontier Developments/Elite Dangerous/` folder alongside `Status.json`.

It is strictly one-way, read-only telemetry — zero network sockets, zero firewall prompts, zero disk flushes on the hot path, and zero game input modification.

---

## Configuration (`nhoe.ini`)

```ini
[Telemetry]
PublishEvents=0
```

- **Off by default (`0`).** Companion apps (like SrvSurvey-XP) or users can flip `PublishEvents=1` in `nhoe.ini` live while Elite Dangerous is running — EDUP-NHOE hot-reloads `nhoe.ini` every ~500 ms and starts or stops `edup-nhoe-events.bin` with no game restart required.
- Works even when Elite Dangerous's window is unfocused or when haptic categories are muted (`Enabled=0` / `Strength=0`).
- **Mid-session live enable note:** If `PublishEvents=1` is toggled on mid-session when all supplemental haptics were disabled at startup, EDUP-NHOE attaches its Wwise hooks live. Emitters registered *before* that moment will not have prior `AttachedToPlayer` / `player_location` state until the next state transition or spawn; newly spawned emitters (such as deployed MEV Rhino Mining Rigs) and spatial/global events classify immediately.
- EDUP-NHOE only creates `edup-nhoe-events.bin` when Elite's existing `Saved Games\Frontier Developments\Elite Dangerous` directory is present (retrying every ~2.5 s if the folder is created shortly after launch).
- Diagnostic fields in `restoration-status.json`: `event_bridge_enabled`, `event_bridge_active`, `event_bridge_error`, `event_bridge_published`.

---

## File Location

- **Windows:** `%USERPROFILE%\Saved Games\Frontier Developments\Elite Dangerous\edup-nhoe-events.bin`
- **Linux / Steam Proton:** `<SteamLibrary>/steamapps/compatdata/359320/pfx/drive_c/users/steamuser/Saved Games/Frontier Developments/Elite Dangerous/edup-nhoe-events.bin`
- **Other Wine / CrossOver / Lutris prefixes:** Always resolve `edup-nhoe-events.bin` inside the exact Elite Dangerous Journal directory already configured in the companion app (alongside `Status.json`).

Open with read sharing enabled (`FileShare.ReadWrite | FileShare.Delete`). Do **not** delete or truncate the file from a reader; EDUP-NHOE reuses the existing mapping across Elite restarts so already-attached readers never encounter `ERROR_USER_MAPPED_FILE`.

> **OneDrive / Reparse-Point Note (Windows):** EDUP-NHOE rejects symlinks, hard links, and cloud reparse points on `edup-nhoe-events.bin` (`event_bridge_error = 5`, `ERROR_ACCESS_DENIED`). If Windows `Saved Games` is redirected into OneDrive with Files On-Demand placeholders, mark the `Elite Dangerous` folder (or `edup-nhoe-events.bin`) **"Always keep on this device"** so it remains a normal local file.

---

## Binary Layout (Little-Endian, 16,448 bytes total)

Source of truth: [event_bridge.hpp](../include/edtrace/event_bridge.hpp).

### Header (64 bytes, offset `0..63`)

| Offset | Type | Field | Description |
|---:|---|---|---|
| `0` | `uint32` | `magic` | `0x56454445` (`"EDEV"`) |
| `4` | `uint32` | `version` | `1` |
| `8` | `uint32` | `header_bytes` | `64` |
| `12` | `uint32` | `slot_bytes` | `64` |
| `16` | `uint32` | `capacity` | `256` (power of two) |
| `20` | `uint32` | `game_pid` | `EliteDangerous64.exe` Windows/Wine PID (diagnostic only; under Proton/CrossOver this is the Wine PID, not the host Linux PID) |
| `24` | `uint64` | `session_id` | Non-zero session token; changes on every Elite restart |
| `32` | `uint64` | `write_seq` | Latest committed 1-based sequence number (`Volatile.Read`) |
| `40` | `uint64` | `heartbeat_ms` | UTC Unix epoch milliseconds, updated every ~500 ms while running (treat producer as stale/crashed if older than ~3 s) |
| `48` | `uint32` | `flags` | Bit `0` (`0x01`): `1` while active, `0` after clean shutdown (if Elite crashes without clean shutdown, detect via stale `heartbeat_ms`) |
| `52` | `uint32[3]` | `reserved` | `0` |

### Ring Slots (256 × 64 bytes, offset `64..16447`)

Slot index for 1-based sequence `seq` is `(seq - 1) & 255`, at byte offset `64 + ((seq - 1) & 255) * 64`.

| Offset | Type | Field | Description |
|---:|---|---|---|
| `0` | `uint64` | `seq_version` | Seqlock counter: odd = write in progress, even = committed |
| `8` | `uint64` | `seq` | 1-based monotonic event sequence number |
| `16` | `uint64` | `tick_ms` | Monotonic milliseconds (`GetTickCount64`) |
| `24` | `uint64` | `unix_ms` | UTC Unix epoch milliseconds (correlates with `Status.json` timestamps) |
| `32` | `uint64` | `game_object` | Wwise `GameObjectID` (correlates same rig across `Spawned` / `Unpack` / `Pack`) |
| `40` | `uint32` | `event_id` | Raw Wwise `EventID` (all `PostEvent` calls pass through raw) |
| `44` | `uint16` | `kind` | `1` = `Post` |
| `46` | `uint16` | `semantic_id` | `SemanticEventId` (`0` = raw/unclassified) |
| `48` | `uint32` | `flags` | Bitmask (see below) |
| `52` | `float32` | `distance_m` | `-1.0` if non-spatial, else meters from listener |
| `56` | `float32` | `azimuth` | `-1.0` (left) to `+1.0` (right), `0.0` if non-spatial |
| `60` | `uint32` | `reserved` | `0` |

### Slot `flags` Bitmask

| Bit | Value | Name | Meaning |
|---:|---:|---|---|
| `0` | `0x01` | `Playing` | Wwise returned a non-zero playing ID |
| `1` | `0x02` | `AttachedToPlayer` | Emitter has `AttachedToPlayer == 1` |
| `2` | `0x04` | `InsidePlayer` | Emitter has `PlayerInsideAndEmitterAttached == 1` |
| `3` | `0x08` | `DockedInShip` | Player is docked in a ship bay |
| `4` | `0x10` | `HasSpatial` | `distance_m >= 0` and finite |
| `5` | `0x20` | `LocalVerified` | Passed EDUP-NHOE local ownership, proximity, and dedup rules |
| `6` | `0x40` | `Duplicate` | Duplicate within EDUP-NHOE's dedup window (e.g. dual-entity `MiningRigSpawned`) |

### `SemanticEventId` Values

| ID | Name | Raw Wwise `event_id` | Notes |
|---:|---|---:|---|
| `0x0000` | `None` | *(any)* | Raw Wwise `PostEvent` without semantic mapping |
| `0x0101` | `MiningRigDeployBarStart` | `4210552952` | `surfaceMiningDrill_GUIDeployBar_b` (local HUD) |
| `0x0102` | `MiningRigDeployBarStop` | `4210552959` | `surfaceMiningDrill_GUIDeployBar_e` (local HUD) |
| `0x0103` | `MiningRigSpawned` | `1588410310` | `surfaceMiningDrill_Spawned` (deduped 500 ms, `<= 30 m` or recent deploy bar) |
| `0x0104` | `MiningRigUnpackStart` | `677351325` | `surfaceMiningDrill_Unpack_b` |
| `0x0105` | `MiningRigUnpacked` | `677351322` | `surfaceMiningDrill_Unpack_e` (rig anchored) |
| `0x0106` | `MiningRigPackStart` | `138697364` | `surfaceMiningDrill_Pack_b` |
| `0x0107` | `MiningRigPacked` | `138697363` | `surfaceMiningDrill_Pack_e` (rig stowed / picked up) |
| `0x0201` | `SrvCargoScoopDeployed` | `1194026000` | `CargoScoop_Deployed_SRV` |
| `0x0202` | `SrvCargoScoopRetracted` | `3352292318` | `CargoScoop_Retracted_SRV` |
| `0x0203` | `ScorpionWheelsStowStart` | `3833773591` | `SRV_WheelsLeft_Stow_b_scorpion_internal` |
| `0x0204` | `ScorpionWheelsDeployStart` | `2320605589` | `SRV_WheelsLeft_Deploy_b_scorpion_internal` |
| `0x0205` | `ScorpionBayStowStart` | `2791859520` | `SRV_Origin_Stow_b_scorpion_internal` |
| `0x0206` | `ScorpionBayDeployStart` | `3729631638` | `SRV_Origin_Deploy_b_scorpion_internal` |
| `0x0207` | `ScorpionAutoRotateStart` | `1326234496` | `SRV_Stow_AutoRotate_b_scorpion_internal` (`playing` may be `0`) |
| `0x0208` | `ScorpionAutoRotateStop` | `1843017547` | `SRV_Stow_AutoRotate_e_scorpion_internal` |
| `0x0301` | `FuelScoopStart` | `80736983` | `kEvFuelReplenishStart` |
| `0x0302` | `FuelScoopStop` | `80736976` | `kEvFuelReplenishStop` |
| `0x0303` | `FuelTankFull` | `3961532664` | `kEvFuelTankFull` |
| `0x0304` | `FsdSuperchargeStart` | `906422701` | `kEvFsdSuperchargeStart` |
| `0x0305` | `FsdSuperchargeStop` | `906422698` | `kEvFsdSuperchargeStop` |
| `0x0306` | `DssProbeLaunched` | `2401123797` | `kEvSaaFireProbe` |
| `0x0307` | `DssPlanetMapped` | `465457460` | `kEvDssComplete` |
| `0x0308` | `CodexScanComplete` | `3875588490` | `kEvCodexScanSuccess` |
| `0x0309` | `LimpetProspectorLatch` | `3071960949` | `kEvLimpetProspectorDataStart` |
| `0x030A` | `LimpetHatchBreakerStart` | `4594795` | `kEvLimpetAttachHatchStart` |
| `0x030B` | `LimpetHatchBreakerStop` | `4594796` | `kEvLimpetAttachHatchStop` |
| `0x030C` | `EscapePodLaunch` | `2464460068` | `kEvEscapePodStart` |
| `0x030D` | `ManifestScanStart` | `4156483204` | `kEvManifestScanLoop` |
| `0x030E` | `ManifestScanComplete` | `2716069343` | `kEvManifestScanComplete` |
| `0x030F` | `ManifestScanEvaded` | `1895401467` | `kEvManifestScanEvaded` |
| `0x0310` | `ManifestJamSuccess` | `512839936` | `kEvManifestJamSuccess` |

---

## Cross-Platform C# Bridge Reader (Windows + Linux Avalonia)

Drop this single file into a C# class library (`EdupEventBridge.dll`) or directly into SrvSurvey-XP (requires `.NET 8+` with `<AllowUnsafeBlocks>true</AllowUnsafeBlocks>` for zero-allocation seqlock reads; zero P/Invoke, works identically on Windows and Linux):

```csharp
using System;
using System.IO;
using System.IO.MemoryMappedFiles;
using System.Threading;
using System.Threading.Tasks;

namespace EdupNhoe.Bridge;

public enum SemanticEventId : ushort
{
    None = 0,
    // MEV Rhino Mining Rig lifecycle
    MiningRigDeployBarStart = 0x0101,
    MiningRigDeployBarStop  = 0x0102,
    MiningRigSpawned        = 0x0103,
    MiningRigUnpackStart    = 0x0104,
    MiningRigUnpacked       = 0x0105,
    MiningRigPackStart      = 0x0106,
    MiningRigPacked         = 0x0107,
    // SRV & Scorpion boarding/scoop milestones
    SrvCargoScoopDeployed   = 0x0201,
    SrvCargoScoopRetracted  = 0x0202,
    ScorpionWheelsStowStart = 0x0203,
    ScorpionWheelsDeployStart = 0x0204,
    ScorpionBayStowStart    = 0x0205,
    ScorpionBayDeployStart  = 0x0206,
    ScorpionAutoRotateStart = 0x0207,
    ScorpionAutoRotateStop  = 0x0208,
    // Space, exploration, limpet & escape-pod milestones
    FuelScoopStart          = 0x0301,
    FuelScoopStop           = 0x0302,
    FuelTankFull            = 0x0303,
    FsdSuperchargeStart     = 0x0304,
    FsdSuperchargeStop      = 0x0305,
    DssProbeLaunched        = 0x0306,
    DssPlanetMapped         = 0x0307,
    CodexScanComplete       = 0x0308,
    LimpetProspectorLatch   = 0x0309,
    LimpetHatchBreakerStart = 0x030A,
    LimpetHatchBreakerStop  = 0x030B,
    EscapePodLaunch         = 0x030C,
    ManifestScanStart       = 0x030D,
    ManifestScanComplete    = 0x030E,
    ManifestScanEvaded      = 0x030F,
    ManifestJamSuccess      = 0x0310,
}

[Flags]
public enum EventFlags : uint
{
    None             = 0,
    Playing          = 1u << 0,
    AttachedToPlayer = 1u << 1,
    InsidePlayer     = 1u << 2,
    DockedInShip     = 1u << 3,
    HasSpatial       = 1u << 4,
    LocalVerified    = 1u << 5,
    Duplicate        = 1u << 6,
}

public readonly record struct EdupEvent(
    ulong Sequence,
    ulong TickMs,
    ulong UnixMs,
    ulong GameObjectId,
    uint RawEventId,
    ushort Kind,
    SemanticEventId SemanticId,
    EventFlags Flags,
    float DistanceMeters,
    float Azimuth)
{
    public bool IsLocalVerified => (Flags & EventFlags.LocalVerified) != 0;
    public bool IsDuplicate => (Flags & EventFlags.Duplicate) != 0;
    public DateTimeOffset UtcTimestamp => DateTimeOffset.FromUnixTimeMilliseconds((long)UnixMs);
}

public sealed class EdupEventBridge : IDisposable
{
    private const uint ExpectedMagic = 0x56454445u; // "EDEV"
    private const uint ExpectedVersion = 1u;
    private const uint HeaderFlagActive = 1u << 0;
    private const int HeaderBytes = 64;
    private const int SlotBytes = 64;
    private const int Capacity = 256;
    private const int TotalBytes = HeaderBytes + SlotBytes * Capacity;
    private const long HeartbeatStaleMs = 3000;
    private static readonly TimeSpan ReopenAfterInactive = TimeSpan.FromSeconds(3);

    private readonly string _filePath;
    private readonly int _pollIntervalMs;
    private readonly CancellationTokenSource _cts = new();
    private Task? _worker;
    private volatile bool _isProducerActive;

    public bool IsProducerActive => _isProducerActive;
    public event Action<EdupEvent>? EventReceived;
    public event Action<Exception>? ErrorOccurred;

    public EdupEventBridge(string eliteJournalFolder, int pollIntervalMs = 25)
    {
        _filePath = Path.Combine(eliteJournalFolder, "edup-nhoe-events.bin");
        _pollIntervalMs = Math.Clamp(pollIntervalMs, 10, 500);
    }

    public void Start() => _worker ??= Task.Run(() => RunLoopAsync(_cts.Token));

    private static void CloseMapping(ref FileStream? stream, ref MemoryMappedFile? mmf,
                                     ref MemoryMappedViewAccessor? view, ref nint basePtr)
    {
        if (view != null && basePtr != 0) view.SafeMemoryMappedViewHandle.ReleasePointer();
        basePtr = 0;
        view?.Dispose(); view = null;
        mmf?.Dispose(); mmf = null;
        stream?.Dispose(); stream = null;
    }

    private async Task RunLoopAsync(CancellationToken ct)
    {
        FileStream? stream = null;
        MemoryMappedFile? mmf = null;
        MemoryMappedViewAccessor? view = null;
        nint basePtr = 0;
        bool attached = false;
        bool waitedForFile = false;
        ulong sessionId = 0;
        ulong lastSeq = 0;
        DateTimeOffset? inactiveSince = null;

        try
        {
            while (!ct.IsCancellationRequested)
            {
                if (basePtr == 0)
                {
                    if (!TryOpen(out stream, out mmf, out view, out basePtr))
                    {
                        _isProducerActive = false;
                        if (!attached) waitedForFile = true;
                        await Task.Delay(1000, ct);
                        continue;
                    }
                    if (!attached && waitedForFile) attached = true; // file appeared after Start(): read from seq 1
                    inactiveSince = null;
                }

                bool live = PollMapped(basePtr, ref attached, ref sessionId, ref lastSeq);
                _isProducerActive = live;
                if (live)
                {
                    inactiveSince = null;
                }
                else
                {
                    inactiveSince ??= DateTimeOffset.UtcNow;
                    // Close and reopen after sustained inactivity so a deleted/recreated
                    // file (especially on Linux inodes) never leaves this reader stranded.
                    if (DateTimeOffset.UtcNow - inactiveSince.Value >= ReopenAfterInactive)
                    {
                        CloseMapping(ref stream, ref mmf, ref view, ref basePtr);
                        inactiveSince = null;
                    }
                }

                await Task.Delay(_pollIntervalMs, ct);
            }
        }
        catch (OperationCanceledException) { }
        finally
        {
            _isProducerActive = false;
            CloseMapping(ref stream, ref mmf, ref view, ref basePtr);
        }
    }

    private unsafe bool TryOpen(out FileStream? stream, out MemoryMappedFile? mmf,
                                out MemoryMappedViewAccessor? view, out nint basePtr)
    {
        stream = null; mmf = null; view = null; basePtr = 0;
        try
        {
            if (!File.Exists(_filePath)) return false;
            stream = new FileStream(_filePath, FileMode.Open, FileAccess.Read,
                                    FileShare.ReadWrite | FileShare.Delete);
            if (stream.Length < TotalBytes) { CloseMapping(ref stream, ref mmf, ref view, ref basePtr); return false; }
            mmf = MemoryMappedFile.CreateFromFile(
                stream, mapName: null, capacity: 0,
                MemoryMappedFileAccess.Read, HandleInheritability.None, leaveOpen: false);
            view = mmf.CreateViewAccessor(0, TotalBytes, MemoryMappedFileAccess.Read);
            byte* p = null;
            view.SafeMemoryMappedViewHandle.AcquirePointer(ref p);
            basePtr = (nint)p;
            return true;
        }
        catch
        {
            CloseMapping(ref stream, ref mmf, ref view, ref basePtr);
            return false;
        }
    }

    private unsafe bool PollMapped(nint baseAddress, ref bool attached, ref ulong sessionId, ref ulong lastSeq)
    {
        byte* basePtr = (byte*)baseAddress;
        if (Volatile.Read(ref *(uint*)(basePtr + 0)) != ExpectedMagic ||
            Volatile.Read(ref *(uint*)(basePtr + 4)) != ExpectedVersion ||
            Volatile.Read(ref *(uint*)(basePtr + 8)) != HeaderBytes ||
            Volatile.Read(ref *(uint*)(basePtr + 12)) != SlotBytes ||
            Volatile.Read(ref *(uint*)(basePtr + 16)) != Capacity)
            return false;

        ulong session = Volatile.Read(ref *(ulong*)(basePtr + 24));
        if (session == 0) return false;

        ulong writeSeq = Volatile.Read(ref *(ulong*)(basePtr + 32));
        ulong heartbeatMs = Volatile.Read(ref *(ulong*)(basePtr + 40));
        uint headerFlags = Volatile.Read(ref *(uint*)(basePtr + 48));
        if (Volatile.Read(ref *(ulong*)(basePtr + 24)) != session)
            return false;

        long nowUnixMs = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds();
        bool live = (headerFlags & HeaderFlagActive) != 0 &&
                    heartbeatMs > 0 &&
                    Math.Abs(nowUnixMs - (long)heartbeatMs) <= HeartbeatStaleMs;

        if (!attached)
        {
            attached = true;
            sessionId = session;
            lastSeq = writeSeq; // skip stale pre-attach history
            return live;
        }
        if (session != sessionId)
        {
            sessionId = session; // Elite restarted -> start fresh from seq 1
            lastSeq = 0;
        }
        if (writeSeq <= lastSeq) return live;
        if (writeSeq - lastSeq > Capacity)
            lastSeq = writeSeq - Capacity;

        for (ulong target = lastSeq + 1; target <= writeSeq; target++)
        {
            byte* slot = basePtr + HeaderBytes + (int)((target - 1) & (Capacity - 1)) * SlotBytes;
            bool sessionChanged = false;
            for (int attempt = 0; attempt < 4; attempt++)
            {
                ulong v1 = Volatile.Read(ref *(ulong*)(slot + 0));
                if ((v1 & 1UL) != 0) continue;
                Thread.MemoryBarrier();

                ulong seq        = *(ulong*)(slot + 8);
                ulong tickMs     = *(ulong*)(slot + 16);
                ulong unixMs     = *(ulong*)(slot + 24);
                ulong gameObject = *(ulong*)(slot + 32);
                uint  eventId    = *(uint*)(slot + 40);
                ushort kind      = *(ushort*)(slot + 44);
                ushort semId     = *(ushort*)(slot + 46);
                uint  flags      = *(uint*)(slot + 48);
                float distanceM  = *(float*)(slot + 52);
                float azimuth    = *(float*)(slot + 56);

                Thread.MemoryBarrier();
                ulong v2 = Volatile.Read(ref *(ulong*)(slot + 0));
                if (Volatile.Read(ref *(ulong*)(basePtr + 24)) != session)
                {
                    sessionChanged = true;
                    break;
                }
                if (v1 == v2 && seq == target)
                {
                    var evt = new EdupEvent(
                        seq, tickMs, unixMs, gameObject, eventId, kind,
                        (SemanticEventId)semId, (EventFlags)flags, distanceM, azimuth);
                    try
                    {
                        EventReceived?.Invoke(evt);
                    }
                    catch (Exception ex)
                    {
                        try { ErrorOccurred?.Invoke(ex); } catch { }
                    }
                    break;
                }
                if (seq > target) break;
            }
            if (sessionChanged) break;
            lastSeq = target;
        }

        return live;
    }

    public void Dispose()
    {
        _cts.Cancel();
        try { _worker?.Wait(500); } catch { }
        _cts.Dispose();
    }
}
```

### Example: SrvSurvey-XP Mining Rig Map Markers

Hold `EdupEventBridge` as a long-lived service field and dispose it on application shutdown:

```csharp
private EdupEventBridge? _bridge;

public void StartTelemetryBridge(string eliteJournalFolder)
{
    _bridge = new EdupEventBridge(eliteJournalFolder);
    _bridge.ErrorOccurred += ex => Log.Warn($"EDUP-NHOE bridge handler error: {ex.Message}");
    _bridge.EventReceived += evt =>
    {
        if (!evt.IsLocalVerified) return;

        if (evt.SemanticId == SemanticEventId.MiningRigSpawned &&
            (evt.DistanceMeters < 0 || evt.DistanceMeters <= 12f))
        {
            // Drop a Mining Rig map marker at current Status.json lat/lon, tagged with evt.GameObjectId
        }
        else if (evt.SemanticId == SemanticEventId.MiningRigPacked)
        {
            // Remove / mark collected the rig marker matching evt.GameObjectId (or nearest within ~25 m)
        }
    };
    _bridge.Start();
}

public void StopTelemetryBridge()
{
    _bridge?.Dispose();
    _bridge = null;
}
```
