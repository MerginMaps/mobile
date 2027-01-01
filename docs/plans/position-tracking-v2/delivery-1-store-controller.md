# Position tracking v2 – delivery step 1: store, controller, desktop tracking provider

Implementation plan for step 1 of the delivery in `position-tracking-plan.md` / `position-tracking-architecture.md`:

> Session store, engine state machine, desktop tracking provider, shared test positions, C++ unit tests.

Branches: step 1 is done on its own branch created from `dev/position-tracking-v2` (the old implementation is already removed there, in #4858), with one pull request into `dev/position-tracking-v2`. Nothing is committed to `dev/position-tracking-v2` directly (§9).

---

## 1. Goal and scope

At the end of step 1 we can, on desktop and in CI:

- start a tracking session, pause, resume and stop it through the controller;
- have the desktop tracking provider generate simulated positions internally and write them into the SQLite store, with the 20 m rule, running distance and recording time;
- kill the tracking provider without Stop and have the controller detect the orphaned session and mark it interrupted, with a classified cause;
- read positions and events back from the store, and drain tracking provider diagnostics into `CoreUtils::log`;
- prove all of that with C++ unit tests, including a 36k-position performance test and the shared test positions.

**In scope**
- `TrackingStore` (schema v1, migrations, all reads and writes the later steps need).
- Shared tracking rules in C++: the 20 m filter, the distance formula, recording-time arithmetic.
- Shared test positions with expected results, written in the C++ tests.
- `AbstractTrackingProvider` interface and `DesktopTrackingProvider`.
- `TrackingController` state machine, tracking provider detection, interruption cause classification, outbox draining.
- `ActiveProject` owns the controller and gives it the current project key. No other `ActiveProject` changes.
- Unit tests.

**Not in this step** (later steps)
- Start checks (including the project's `PositionTracking/Enabled` setting), the saver, the final Stop point, Retry: step 2. In step 1, Stop leaves the session in `stopped` and nothing is written to a layer.
- Track renderer, drawer, events list model, history, recovery prompt, project-opening block, reader gating: step 3.
- Android and iOS tracking providers, notification, Live Activity: steps 4–7.
- `@tracking_*` variables in `VariablesManager`: step 2 (needed by the saver).

---

## 1a. Diagrams

### Components and data flow

Solid arrows are calls or signals inside the Qt process; dotted arrows are reads and writes to the SQLite file. The tracking provider and the controller each hold their **own** `TrackingStore` connection, as the Android service (another process) and the iOS tracking provider will later. Commands go one way, controller → tracking provider; everything the tracking provider produces comes back only through the store.

```mermaid
flowchart LR
    subgraph Qt["Qt app process"]
        AP["ActiveProject"]
        ENG["TrackingController"]
        CLS["InterruptionClassifier<br/>(pure functions)"]
        LOG["CoreUtils::log<br/>(diagnostic log)"]
        QML["QML: drawer, renderer<br/>(step 3)"]

        subgraph REC["Tracking provider (desktop, in-process)"]
            DR["DesktopTrackingProvider<br/>: AbstractTrackingProvider"]
            SIM["SimulatedTrackSource<br/>(internal generator)"]
        end

        RULES["TrackingRules<br/>isKept · distanceMeters<br/>recordingTimeMs · closeStretch"]
        TYPES["Tracking (trackingtypes)<br/>Fix · Position · Session · Event<br/>enums · formatTime · parseTime · Clock"]
        ES[("TrackingStore<br/>controller connection")]
        RS[("TrackingStore<br/>tracking provider connection")]
    end

    DB[("tracking.db<br/>SQLite, WAL<br/>sessions · positions · events · diagnostics_outbox")]

    AP -- "owns, setProject() on localProjectChanged" --> ENG
    ENG -- "factory → start / pause / resume / stop<br/>isAlive()" --> DR
    SIM -- "fixProduced (timer or step())" --> DR
    DR -- "appendPosition<br/>setRecordingState<br/>appendOutbox" --> RS
    RS -. "writes" .-> DB
    ES -. "reads positions, session, events, outbox<br/>writes start / recovery_choice / discard events,<br/>markInterrupted · markStopped · markDiscarded" .-> DB
    ENG -- "uses" --> ES
    ENG -- "classify(cause, exitInfo, flags)" --> CLS
    ENG -- "takeOutbox → log" --> LOG
    ENG -- "state · distance · positionsAppended" --> QML
    RS -- "applies" --> RULES
    ENG -- "recording time" --> RULES
    ES -. "uses" .- TYPES
```

### Classes

All shared structs, enums and helpers are in the `Tracking` namespace (`trackingtypes.h/.cpp`); the diagram leaves out the `Tracking::` prefix.

```mermaid
classDiagram
    direction LR

    class ActiveProject {
        +ActiveProject(..., trackingStorePath, parent)
        +trackingController() TrackingController*
        -mTrackingController : unique_ptr~TrackingController~
    }

    class TrackingController {
        <<QObject>>
        +state : State
        +sessionId : qint64
        +startedAt : QDateTime
        +recordingTimeBase : QDateTime
        +recordedMs : qint64
        +distanceMeters : double
        +interruptionCause : QString
        +interruptedAt : QDateTime
        +storeAvailable : bool
        +projectKey : QString
        +TrackingController(storePath, ProviderFactory, Clock)
        +start(projectKey, layerId) bool
        +pause() bool
        +resume() bool
        +stop() bool
        +resumeInterrupted() bool
        +stopInterrupted() bool
        +discard() bool
        +setProject(projectKey)
        +refresh()
        +checkProvider()
        -readNewPositions()
        -drainOutbox()
        -markOrphanedSessionInterrupted(session)
        -ensureStoreOpen() bool
        -waitForState(id, state, timeoutMs) bool
        positionsAppended(QVector~Position~)
    }

    class AbstractTrackingProvider {
        <<interface>>
        +name() QString
        +start(sessionId) bool
        +pause(origin) bool
        +resume(origin) bool
        +stop(origin) bool
        +isAlive() bool
    }

    class DesktopTrackingProvider {
        +DesktopTrackingProvider(storePath, Settings, Clock)
        -mStore : TrackingStore
        -mSource : SimulatedTrackSource
        -source() SimulatedTrackSource*
        -onFix(Fix)
        -outbox(message)
    }

    class TrackingStore {
        +defaultPath() QString
        +open(path) OpenResult
        +createSession(projectKey, layerId, time, startDetails) qint64
        +markInterrupted(id, cause, time, event) bool
        +markStopped(id, time, event) bool
        +markSaved(id, fid, time) bool
        +markDiscarded(id, time, event) bool
        +appendEvent(id, time, event) bool
        +insertFinalPoint(id, fix) optional~Position~
        +setLabels(id, labels, distanceFormat) bool
        +deletePositions(id) bool
        +deletePositionsOfProject(projectKey) bool
        +appendPosition(id, fix) optional~Position~
        +setRecordingState(id, state, time, event, cause) bool
        +setContextFlags(id, batteryOptimized, powerSave) bool
        +appendOutbox(id, time, message) bool
        +openSession(ok) optional~Session~
        +session(id, ok) optional~Session~
        +positionsAfter(id, rowId, limit) QVector~Position~
        +lastPosition(id, stretch) optional~Position~
        +positionCount(id) qint64
        +eventsOf(id) QVector~Event~
        +sessions() QVector~Session~
        +takeOutbox() QVector~OutboxEntry~
    }

    class TrackingRules {
        <<namespace>>
        +isKept(hAcc) bool
        +distanceMeters(lon1, lat1, lon2, lat2) double
        +recordingTimeMs(recordedMs, stretchStart, now) qint64
        +closeStretch(recordedMs, stretchStart, end) qint64
    }

    class InterruptionClassifier {
        <<namespace>>
        +classify(recordedCause, exitInfo, flags) InterruptionCause
        +causeFromExitReason(reason) InterruptionCause
    }

    class SimulatedTrackSource {
        +SimulatedTrackSource(Settings, Clock)
        +start()
        +stop()
        +step(count)
        +skip(count)
        +producedCount() int
        fixProduced(Fix)
    }

    class Tracking {
        <<namespace>>
        Fix
        Position
        Session
        EventRecord
        Event
        OutboxEntry
        SessionState
        InterruptionCause
        EventType
        EventOrigin
        PositionSource
        Clock
        +toString(enum) QString
        +formatTime(time) QString
        +parseTime(value) QDateTime
        +systemNow() QDateTime
    }

    class TestPosition {
        <<test>>
    }

    ActiveProject *-- TrackingController : owns
    TrackingController *-- TrackingStore : controller connection
    TrackingController o-- AbstractTrackingProvider : commands (one way)
    AbstractTrackingProvider <|.. DesktopTrackingProvider
    DesktopTrackingProvider *-- TrackingStore : tracking provider connection
    DesktopTrackingProvider *-- SimulatedTrackSource : generates fixes
    TestPosition ..> DesktopTrackingProvider : friend, drives source()
    TrackingStore ..> TrackingRules : appendPosition, state changes
    TrackingController ..> TrackingRules
    TrackingController ..> InterruptionClassifier
    TrackingStore ..> Tracking
    TrackingController ..> Tracking
```

### Start, record, pause, stop

```mermaid
sequenceDiagram
    autonumber
    participant UI as QML (step 3) / test
    participant E as TrackingController
    participant ES as TrackingStore (controller)
    participant R as DesktopTrackingProvider
    participant RS as TrackingStore (tracking provider)
    participant SIM as SimulatedTrackSource
    participant DB as tracking.db

    UI->>E: start(project, layer)
    E->>ES: createSession()
    Note over ES: one transaction: session row (recording, stretch 0) + start event (app)
    ES->>DB: INSERT sessions, events
    E->>R: factory() → start(sessionId)
    alt tracking provider starts
        R->>RS: setRecordingState(recording) + provider_started (provider)
        Note over RS: one transaction<br/>details: location_source = simulated
        R->>RS: appendOutbox(started, settings without coordinates)
    else it doesn't
        E->>ES: markDiscarded(id) + discard (controller), reason=provider_not_started
        Note over E: start() returns false, no session is left open
    end

    loop every fix while alive and not paused
        SIM-->>R: fixProduced(Fix)
        R->>RS: appendPosition(fix)
        Note over RS: isKept() · distanceMeters()<br/>one transaction: position + session distance
        RS->>DB: INSERT positions, UPDATE sessions
    end

    loop refresh() every 1 s while a session is recording or paused and the app is active
        E->>ES: session(id), positionsAfter(lastRowId) in pages, takeOutbox()
        ES->>DB: SELECT / DELETE outbox
        E-->>UI: positionsAppended(kept), sessionChanged, stateChanged
        E->>E: CoreUtils::log("[session N] …")
    end

    UI->>E: pause()
    E->>R: pause(app)
    R->>RS: setRecordingState(paused) + pause event (app)
    Note over RS: stretch time folded into recorded_ms
    UI->>E: resume()
    E->>R: resume(app)
    R->>RS: setRecordingState(recording, stretch+1) + resume event (app)

    UI->>E: stop()
    E->>R: stop(app)
    R->>RS: setRecordingState(stopped) + stop event (app)
    E->>ES: waitForState(stopped, STOP_TIMEOUT_MS)
    Note over E: success: release the provider<br/>step 2: final point, saver, markSaved, deletePositions
```

### Interruption and recovery

```mermaid
sequenceDiagram
    autonumber
    participant AP as ActiveProject
    participant E as TrackingController
    participant C as InterruptionClassifier
    participant ES as TrackingStore (controller)
    participant R as DesktopTrackingProvider
    participant L as CoreUtils::log

    Note over R: tracking provider destroyed without stop()<br/>session stays "recording" in the store

    Note over AP,E: checkProvider(): controller constructed at app start,<br/>app becomes active, or provider failed to start
    E->>ES: openSession()
    alt session recording/paused and R.isAlive()
        E->>R: keep it, keep polling
    else session recording/paused and tracking provider gone
        E->>ES: lastPosition(id, current stretch), lastPosition(id), positionCount(id)
        E->>C: classify(recorded cause, exitInfo, context flags)
        C-->>E: InterruptionCause
        Note over E: recording: close the stretch at the later of<br/>stretch start and last position in it.<br/>paused: now
        E->>ES: markInterrupted(cause, time) + interruption event (controller)
        Note over ES: details: cause, position_count,<br/>last_position_time, battery_optimized, power_save
        E->>L: cause, last position time, position count, flags
    else session already interrupted or stopped
        E->>E: expose state only
    end

    alt user picks Resume
        E->>ES: appendEvent(recovery_choice, choice=resume)
        E->>R: new provider from factory, start(sessionId) → new stretch
        Note over R: own store connection:<br/>setRecordingState(recording) + provider_started
    else Stop & save
        E->>ES: markStopped(id, time) + recovery_choice, choice=stop
        Note over E: step 2: save without final point
    else Discard
        E->>ES: markDiscarded(id, time) + recovery_choice, choice=discard, deletes positions in the same transaction
        Note over ES: a discard outside recovery writes a discard event instead
    end
```

---

## 2. Files

New directory `app/position/tracking/` (the old one was removed; the name is free again).

| File | Content |
|---|---|
| `trackingtypes.h/.cpp` | Namespace `Tracking`: plain structs and enums shared by store, tracking provider and controller: `Fix`, `Position`, `Session`, `EventRecord`, `Event`, `OutboxEntry`, `SessionState`, `InterruptionCause`, `EventType`, `EventOrigin`, `PositionSource`. Also the string conversions, the store's timestamp format (`formatTime()` / `parseTime()`), the injectable `Clock` and `systemNow()`. The `details` keys of each event type are documented next to the event types. |
| `trackingrules.h/.cpp` | Namespace `TrackingRules`, pure functions: `isKept( horizontalAccuracy )`, `distanceMeters( lon1, lat1, lon2, lat2 )`, and the recording-time arithmetic `recordingTimeMs()` and `closeStretch()`. The reference implementation the Java and Swift tracking providers port. |
| `trackingstore.h/.cpp` | `TrackingStore`: SQLite connection, schema, migrations, typed reads and writes. No Qt SQL, SQLite C API only. |
| `abstracttrackingprovider.h/.cpp` | Tracking provider interface: `name()`, `start( sessionId )`, `pause( origin )`, `resume( origin )`, `stop( origin )`, `isAlive()` (§6). |
| `desktoptrackingprovider.h/.cpp` | `DesktopTrackingProvider` and its internal position generator, `SimulatedTrackSource` (§6). No dependency on `PositionKit`. |
| `trackingcontroller.h/.cpp` | `TrackingController` (QObject, exposed to QML later) (§7). |
| `interruptionclassifier.h/.cpp` | Namespace `InterruptionClassifier`, pure functions: recorded cause + optional Android exit-reason info + context flags → `InterruptionCause` (§7). |
| `app/activeproject.h/.cpp` (existing) | Owns the controller, exposes it as the `trackingController` property, new `trackingStorePath` constructor parameter (§7). |
| `app/main.cpp` (existing) | Hidden `--trackingStoreWriter` mode for the multi-process test, handled before QGIS and the UI start (§8). Passes a temp tracking store path to `ActiveProject` when tests run. |
| `app/test/testposition.h/.cpp` (existing) | New tracking test slots (§8). |
| `app/test/testutils.h/.cpp` (existing) | `TestUtils::testTrackingStorePath()`, used by the tests that construct an `ActiveProject` (`testactiveproject.cpp`, `testmerginapi.cpp`). |

CMake:
- Add the sources and headers to `MM_SRCS` / `MM_HDRS` in `app/CMakeLists.txt` (all platforms: the store and controller are used on Android and iOS too; only the desktop tracking provider could be desktop-only, but it's kept on all platforms so the branch stays testable on devices before steps 4–5).
- Link SQLite explicitly: `target_link_libraries( MerginMaps PUBLIC unofficial::sqlite3::sqlite3 )`. `find_package(unofficial-sqlite3)` already exists in the top-level `CMakeLists.txt`. Make sure this is the same vcpkg copy QGIS and Spatialite use, and that no system `libsqlite3` gets linked on iOS/macOS (check the link line in the macOS build).
- No test registration changes: the tests are added to the existing `TestPosition` (`--testPosition`).

---

## 3. Tracking store

### Location
- `QStandardPaths::AppDataLocation` + `/tracking/tracking.db` on desktop.
- On Android, Qt's `AppDataLocation` maps to the internal files directory (`Context.getFilesDir()`), which the Java service can compute itself: verify before step 4 and document the exact path.
- On iOS the tracking provider must compute the path natively (`Library/Application Support/...`), so we fix the relative path now (`tracking/tracking.db`) and confirm Qt resolves to the same directory.
- Never under the projects directory.
- `TrackingStore::open()` creates the directory if needed (see "Creation and opening"). The store path is injectable, so tests use a temp dir.

### Connection settings
Applied on every open, by every process:
- `PRAGMA journal_mode=WAL;`
- `PRAGMA synchronous=FULL;` (durability on power loss, per the architecture)
- `PRAGMA foreign_keys=ON;`
- `sqlite3_busy_timeout( db, 5000 )` (Android: two processes).
- Schema version in `PRAGMA user_version` (see "Creation and opening").

### Creation and opening

**Only the C++ `TrackingStore` creates the file and the schema, and only it migrates.**
- The Java and Swift code (steps 4–5) open the file without the create flag (`SQLITE_OPEN_READWRITE` only) and check `user_version`.
- If the file is missing, they do nothing: there can't be a session to record or recover. The Android service is only started by the app after the controller has created the session; the boot and update receivers and the iOS launch hook just exit.
- If `user_version` is one they don't know, they write nothing, and log what they can.
- So the schema is written once, in C++, never in three languages.

**When:** the controller opens the store when it's constructed, at every app start. It needs it anyway to look for an open session (and later for the history page). An empty database is a few KB, so creating it up front is cheaper than a "no database yet" branch everywhere.

**How `TrackingStore::open()` creates it:**
1. Create the `tracking/` directory if it's missing.
2. `sqlite3_open_v2( path, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE )`: creates an empty file if there's none.
3. Apply the connection settings above. `journal_mode=WAL` is set outside any transaction; it's stored in the file, so later opens keep it. Switching a new file to WAL needs an exclusive lock and SQLite doesn't call the busy handler for it, so when another connection is creating the same file it fails with `SQLITE_BUSY` (or leaves the mode unchanged) at once; `open()` retries it until `BUSY_TIMEOUT_MS`.
4. Create or migrate the schema in one transaction:

   ```sql
   BEGIN IMMEDIATE;          -- takes the write lock; another connection waits (busy timeout)
   PRAGMA user_version;      -- 0 = new, empty file
   -- 0:             CREATE TABLE … (all of v1), PRAGMA user_version = 1
   -- < current:     run the migrations in order, bump user_version
   -- = current:     nothing
   -- > current:     ROLLBACK, log, refuse to open
   COMMIT;
   ```

   Because the version is set in the same transaction as the tables, a file never ends up with half a schema. If two connections open at the same time (the controller and the desktop tracking provider, or the multi-process test writer), the second waits for the lock, then sees the current version and does nothing.

**A broken file.** If opening, the schema check or the migration fails (other than a newer schema version):
1. close the connection and move the file and its `-wal` / `-shm` files aside as `tracking.db.broken-<UTC time>` (same folder);
2. log it with the SQLite error;
3. create a fresh store as above.

Tracking keeps working, and the broken file stays on the device for support. A newer schema version (e.g. after a downgrade) is not treated as broken: the store refuses to open and tracking is unavailable until the app is updated, so no data is thrown away.

**iOS file protection (step 5).** The app records in the background with the screen locked. With iOS's strictest data protection class, files can't be opened while the device is locked. The database and its `-wal` / `-shm` files must use `NSFileProtectionCompleteUntilFirstUserAuthentication`, set on the `tracking/` directory so new files inherit it. On Android, `BOOT_COMPLETED` arrives after the user unlocks the phone, so the internal files directory is available to the receivers.

### Schema v1 (draft, names to be confirmed in review)

```sql
CREATE TABLE sessions (
  id                      INTEGER PRIMARY KEY,
  uuid                    TEXT NOT NULL UNIQUE,     -- @tracking_session_id
  project_key             TEXT NOT NULL,            -- Project::id() / LocalProject::id()
  layer_id                TEXT NOT NULL,
  state                   TEXT NOT NULL,            -- recording | paused | interrupted | stopped | saved | discarded
  state_changed_at        TEXT NOT NULL,            -- UTC timestamp, see "Timestamps" below
  state_cause             TEXT,                     -- e.g. interruption cause
  started_at              TEXT NOT NULL,
  stopped_at              TEXT,
  recorded_ms             INTEGER NOT NULL DEFAULT 0, -- accumulated, excluding pauses/interruptions
  stretch_started_at      TEXT,                     -- start of the current recording stretch, NULL when not recording
  current_stretch         INTEGER NOT NULL DEFAULT 0,
  distance_m              REAL NOT NULL DEFAULT 0,
  battery_optimized       BOOLEAN CHECK (battery_optimized IN (0, 1)), -- NULL = unknown
  power_save              BOOLEAN CHECK (power_save IN (0, 1)),        -- NULL = unknown
  live_activity_id        TEXT,                     -- iOS
  saved_fid               INTEGER,
  labels_json             TEXT,                     -- translated labels for notification / Live Activity
  distance_format_json    TEXT                      -- unit system, abbreviations, thresholds, precision, separators
);

CREATE TABLE positions (
  id            INTEGER PRIMARY KEY,
  session_id    INTEGER NOT NULL REFERENCES sessions(id),
  stretch       INTEGER NOT NULL,
  time          TEXT NOT NULL,                      -- provider time, UTC timestamp
  lon           REAL NOT NULL,
  lat           REAL NOT NULL,
  ellipsoidal_h REAL,                               -- NULL if unknown
  h_acc         REAL,
  v_acc         REAL,
  speed         REAL,
  kept          BOOLEAN NOT NULL CHECK (kept IN (0, 1)),
  distance_m    REAL NOT NULL,                      -- running session distance at this position
  source        INTEGER NOT NULL DEFAULT 0          -- 0 tracking provider, 1 final Stop point (height already converted)
);
CREATE INDEX positions_session ON positions(session_id, id);

CREATE TABLE events (
  id          INTEGER PRIMARY KEY,
  session_id  INTEGER NOT NULL REFERENCES sessions(id),
  time        TEXT NOT NULL,
  type        TEXT NOT NULL,
  origin      TEXT NOT NULL,                        -- provider | controller | notification | live_activity | receiver | app
  details     TEXT                                  -- JSON, never coordinates
);
CREATE INDEX events_session ON events(session_id, id);

CREATE TABLE diagnostics_outbox (
  id          INTEGER PRIMARY KEY,
  session_id  INTEGER,
  time        TEXT NOT NULL,
  message     TEXT NOT NULL
);
```

**Booleans** are stored as `0` / `1`. SQLite has no real boolean type (`BOOLEAN` is only a numeric affinity), so each boolean column has a `CHECK (… IN (0, 1))`. A value written as `true`, `"1"` or `2` by any of the C++, Java or Swift writers is rejected instead of silently stored. Nullable booleans (`battery_optimized`, `power_save`) use `NULL` for unknown, which the check allows.

**Timestamps** are `TEXT` in one fixed format: ISO 8601, UTC, always with milliseconds and a `Z` suffix, e.g. `2026-12-16T08:10:03.250Z`.
- The format is fixed-width, so sorting and comparing the strings sorts by time, and SQLite's date functions read them directly.
- Every writer must produce exactly this format. Java's `Instant.toString()` drops the milliseconds when they are zero, and Swift's `ISO8601DateFormatter` omits them unless `.withFractionalSeconds` is set. So each platform uses an explicit formatter, and the schema reference for steps 4–5 calls this out.
- Durations stay integers: `recorded_ms` is milliseconds of recording time, not a point in time.
- The recording-time arithmetic (§4) parses the timestamps; the store exposes them as `QDateTime` (UTC) in C++.

**Start events.** Starting a session writes two different events, never two `start`s:

| Event | Written by | Origin | Details | Shown in the events list |
|---|---|---|---|---|
| `start` | the controller, in the same transaction as the new session row | `app` | position provider selected in the app, location and notification permission state, battery-optimised, power-save | "Tracking started" |
| `provider_started` | the tracking provider, in the same transaction as setting the session to `recording` | `provider` | location source chosen, fallback reason if any, `restart: true` when the provider resumed the session after its own restart (Android) | technical, behind "Show technical details" |

- `start` is "the user started tracking"; `provider_started` is "the tracking provider actually began recording". A `start` with no `provider_started` before an interruption means the provider never came up (e.g. the Android foreground service failed to start), which support has to tell apart from a provider that died later.
- `provider_started` is also written on every resume after an interruption, and with `restart: true` when the Android service resumes the session after a system restart of its process, so every change to `recording` has its event.
- The session is created directly as `recording`; there's no separate "starting" state. If the provider's `start()` fails, the controller discards the session at once (§7), so a recording that never began isn't offered for recovery. If `start()` succeeds but the provider never comes up (e.g. a platform service that dies before writing `provider_started`), the alive check marks the session interrupted as usual.

Enum values are stored as stable lowercase strings (not ints), so Java and Swift can write them without sharing a header. `trackingtypes.h` owns the canonical list; the same list is copied into a short schema reference in the message of the store commit, for steps 4–5.

The JSON keys of each event type's `details` are defined during implementation, next to the event types in `trackingtypes.h`, and listed in the same schema reference. They hold machine-readable facts (causes, flags, sources, counts), never coordinates; the events list builds its translated text from them (step 3).

### API (sketch)

All writes that belong together run in one transaction. If `COMMIT` fails, the transaction is rolled back: SQLite keeps it open after a failed `COMMIT`, and the connection could not start another one.

- **Lifecycle:** `open( path )`, `close()`, `schemaVersion()`.
- **Controller writes:** `createSession( … ) → id`, `markInterrupted( id, cause, time )` (only if still `recording`/`paused`; returns whether it changed), `markStopped( id, time )` ("Stop & save" from the interrupted state, where no tracking provider runs), `markSaved( id, fid )`, `markDiscarded( id )` (deletes its positions in the same transaction), `deletePositions( sessionId )`, `deletePositionsOfProject( projectKey )`, `appendEvent( … )`, `insertFinalPoint( … )` (step 2 uses it).
- **Tracking provider writes:** `appendPosition( sessionId, fix ) → TrackingPosition` (applies the rules, updates `distance_m` on the session, all in one transaction), `setRecordingState( id, state, cause, time )` (also updates `recorded_ms`, `stretch_started_at`, `current_stretch`), `setContextFlags( … )`, `appendOutbox( … )`.
- **Reads:** `openSession()` (the one session in `recording`/`paused`/`interrupted`/`stopped`, at most one), `session( id )`; both take an optional `bool *ok` that is false when the read failed (e.g. `SQLITE_BUSY` or an I/O error), so a failed read isn't mistaken for "no session"; `positionsAfter( sessionId, rowId, limit )`, `eventsOf( sessionId )`, `sessions()` (history, newest first), `takeOutbox()` (read and delete in one transaction; checks for rows with a plain read first, so an empty outbox takes no write lock).

The "at most one open session" invariant is enforced in `createSession` (refuses if one exists).

### Retention
Implemented as store operations now, wired in later steps:
- after save or Discard: positions deleted, session row and events stay;
- project removed: positions of its sessions deleted, rows and events stay;
- nothing ever deletes `sessions` or `events`.

---

## 4. Shared tracking rules

Written once in C++ here and unit-tested there. The Java and Swift tracking providers port the same rules; per the plan, the native code has no unit tests and is checked only in the device field tests.

- **Filter:** a fix is kept if `0 < h_acc <= 20` m. Every fix is stored, kept or not; a fix with unknown (missing or zero) accuracy is stored with `kept = 0`.
- **Distance:** sum of the distances between consecutive kept positions within the same stretch. The first kept position of a stretch adds 0, so jumps across pauses and interruptions don't count.
- **Distance formula:** haversine on a sphere with the mean Earth radius 6 371 008.8 m. Chosen because it's trivially identical in C++, Java and Swift. Not `Location.distanceBetween` / `CLLocation.distance`, whose implementations differ. Over a 10 h track the difference to an ellipsoidal length is well under 0.5 %.
- **Recording time:** `recorded_ms + ( now − stretch_started_at )` while recording, `recorded_ms` otherwise. Pause, stop and interruption fold the open stretch into `recorded_ms`. Resume sets `stretch_started_at = now` and increments `current_stretch`.
- **Interruption timing:** when the controller marks an orphaned session interrupted, the open stretch is closed at the **time of the last stored position** (or `stretch_started_at` if there is none), not at "now". Otherwise the gap would count as recording time.

---

## 5. Shared test positions

The test positions and their expected results live directly in the C++ test, as a data-driven QTest (`testTrackingSharedPositions_data()` with one `QTest::newRow` per case). There is no separate data file: the native tracking providers aren't unit-tested, so nothing outside the C++ tests reads them.

Each row holds a sequence of fixes (stretch, time, lon, lat, ellipsoidal height, horizontal and vertical accuracy, speed) and, per fix, the expected kept flag and running distance.

Cases (each is a separate sequence, distance restarts per case):
- straight walk, all accurate;
- accuracy exactly 20 m (kept) and 20.01 m (dropped);
- missing or zero accuracy (stored, not kept);
- a bad fix between two good ones (the bad one doesn't break the distance);
- a pause: two stretches, the jump between them doesn't count;
- an interruption with a large jump (same as pause, different stretch);
- standing still with jitter (documents current behaviour: jitter is counted; the field tests decide on a stationary filter);
- crossing the antimeridian and a high latitude, to catch formula mistakes;
- duplicate timestamps (both stored and evaluated like any other fix; there's no de-duplication rule).

Expected kept flags and distances are computed once with an independent implementation (e.g. a throwaway Python script), outside our C++ code, so the C++ test doesn't check itself against itself. Only the resulting values go into the test code; the script isn't kept. The commit message says how the values were produced.

---

## 6. Desktop tracking provider

`DesktopTrackingProvider : AbstractTrackingProvider`, in-process, in `desktoptrackingprovider.h/.cpp`.

### Tracking provider interface
`AbstractTrackingProvider : QObject` (`abstracttrackingprovider.h/.cpp`) is what the controller talks to on every platform:
- `name()`: short name for diagnostics.
- `start( sessionId )`: starts recording into a session the controller has already created, or an interrupted one being resumed; writes `provider_started`.
- `pause( origin )`, `resume( origin )`, `stop( origin )`: write the state change and its event with the given `Tracking::EventOrigin` in one transaction.
- `isAlive()`: true while the provider is recording or paused a session.

Commands go one way, controller to provider. Everything the provider produces goes only to the store, which keeps the controller the same whether the provider is in-process (desktop, iOS) or in another process (Android).

### Desktop tracking provider
- Created by the controller through its factory, on desktop and as a fallback anywhere a platform tracking provider isn't built yet, so the branch stays testable on devices before steps 4–5.
- Constructor: `DesktopTrackingProvider( storePath, SimulatedTrackSource::Settings = {}, Tracking::Clock = {} )`. It opens **its own** `TrackingStore` connection, as the platform tracking providers will. The clock defaults to `Tracking::systemNow`; tests pass a manual clock.
- Doesn't use `PositionKit`. It owns its position source, `SimulatedTrackSource`, and writes every position the source produces with `appendPosition`, but only while alive and not paused. This mirrors the platform tracking providers, which also get positions from their own location API and not from `PositionKit`.
- Commands:
  - `start` writes `provider_started` (origin `provider`) with the details `{ "location_source": "simulated" }` and starts the source. `start` itself is written by the controller (§3, "Start events"). A second `start` while alive is refused.
  - `pause`, `resume`, `stop` write the state change and the matching event with the origin passed with the command (`app` here; notification or Live Activity on the platforms). `resume` starts a new stretch in the store. `pause` and `stop` write the state first and stop the source only after it succeeds, so a failed write leaves the source, the provider and the store all still recording.
- `isAlive()`: true between `start` and `stop`. Its destructor writes nothing, so destroying it without `stop()` leaves the session `recording`, which is exactly how a killed tracking provider looks to the controller. The tests use this.
- Writes its own diagnostics to the outbox, like the platform tracking providers will, so the outbox path is exercised on desktop: on start (interval, radius, speed, timer mode, never the start point, since diagnostics never hold coordinates), on stop (number of positions), and the first failed position write.
- Tests drive the source through the private `source()` accessor; `TestPosition` is a friend class.

### `SimulatedTrackSource`
A small class in `desktoptrackingprovider.h/.cpp`, not the existing `SimulatedPositionProvider`.
- Produces `Tracking::Fix` values directly in the store's terms: WGS84 lon/lat, **ellipsoidal** height, `h_acc`, `v_acc` (1.5 × `h_acc`), speed and a UTC timestamp. No geoid or antenna-height conversion, no `PositionTransformer`, no QGIS.
- Moves along a circle on a local tangent plane at a constant speed around a start point. `Settings`:
  - `startLongitude`, `startLatitude`: default is the point `SimulatedPositionProvider` uses;
  - `startTime`: time of the first position from `step()`, default 2026-01-01 08:00 UTC;
  - `useTimer`: default true; when false, positions only come from `step()`;
  - `radiusMeters` 100, `speedMetersPerSecond` 1.4, `intervalMs` 1000, `baseEllipsoidalHeight` 200;
  - `seed`: for the small noise on accuracy and height; 0 picks a random seed;
  - `accuracyPattern`: horizontal accuracies repeated in order, 0 meaning unknown; default `{ 3, 4, 5, 25, 4, 0, 6, 3.5 }`.
- The default accuracy pattern mixes good positions with one above 20 m and one with unknown accuracy in every 8, so the kept rule is exercised in every run, not just in the unit tests.
- Two ways to run:
  - **Timer** (manual testing in the app): `start()`/`stop()` drive a `QTimer` with the interval and stamp positions with the clock.
  - **Step** (tests): `step( count )` produces positions synchronously, stamped at `startTime` + index × interval, continuing from the last one on the next call. `skip( count )` moves on by `count` intervals without producing positions.
  - The same seed gives the same track, so tests are deterministic and fast.
- Pause: the source keeps moving while paused, so the gap between stretches is visible on the map. In timer mode `stop()` remembers the time and the next `start()` moves the position on by the paused time; in step mode the tests call `skip()` for the paused intervals.
- `fixProduced( Tracking::Fix )` is the only output; `producedCount()` counts produced positions.

### Why not `PositionKit`
It emits `positionChanged` on any field change, so positions would need de-duplicating; the existing simulated provider gives random accuracy (including 0) and local-time timestamps; its heights are already geoid- and antenna-corrected and would have to be converted back. None of that is what the platform tracking providers will do, and all of it would make the tests flaky.

**Consequence:** on desktop the recorded track doesn't follow the position marker on the map, which still comes from `PositionKit`. That's accepted: the desktop tracking provider exists to exercise the store, controller and UI, not to record real tracks. Step 2's final Stop point, taken from the map's position, is checked against the same freshness and 20 m rules, and the saver tests feed it explicitly.

**Why in-process, not a subprocess.** A subprocess would match Android more closely, but:
- it would need a command channel (socket or stdin) that no platform uses;
- it can't run on iOS, whose real tracking provider is in-process anyway;
- it would make CI slower and more timing-sensitive.

The one Android risk it would cover, two processes sharing the database, is tested directly by `testTrackingStoreMultiProcess` (§8).

---

## 7. Tracking controller

`TrackingController : QObject`, owned by `ActiveProject`, in `trackingcontroller.h/.cpp`.

Constructor: `TrackingController( storePath, ProviderFactory, Tracking::Clock = {} )`, where `ProviderFactory` is `std::function<std::unique_ptr<AbstractTrackingProvider>()>` and the clock defaults to `Tracking::systemNow`. Constants: `POLL_INTERVAL_MS` 1000, `POSITIONS_PAGE_SIZE` 1000, `STOP_TIMEOUT_MS` 5000.

### Lifetime
The controller is created once at app start and lives as long as the app runs. Whether the loaded project has tracking enabled doesn't create or destroy it, because:
- At startup it has to read the store before any project is loaded, so `ActiveProject` can open the project of the open session (step 3).
- An open session must stay controllable (stop, save, discard, recover) even if the project's `PositionTracking/Enabled` setting is turned off, e.g. by a sync that reloads the project while recording.
- An interrupted session must be detected and offered for recovery whatever the project's setting is now.
- Some of its work belongs to no project: tracking history, outbox draining, retention.
- On Android the tracking provider's service can already be running when the app process starts, and the controller has to reattach to it (step 4).

When no session is open, it holds one open store connection and nothing else: the 1 s timer runs only while a session is recording or paused, and a tracking provider is created only on start or reattach, through the factory. `trackingController` is therefore a `CONSTANT` property and never null in QML.

If the store can't be opened (not even after moving a broken file aside), the controller still exists with `storeAvailable` false, logs why, and refuses every command. The failure can be transient (e.g. the file locked by another process), so the open is retried on the next `start()` and in every alive check (construction and every return to the foreground); `storeAvailableChanged` is emitted when it succeeds.

The project's `PositionTracking/Enabled` setting gates starting a new session, not the controller: step 2 adds it as a Start check (`start()` refuses when disabled), and step 3's UI hides the toolbar button for disabled projects unless a session is open. If tracking is disabled, or the tracking layer removed, while a session is open, the session can still be stopped; step 2's saver then fails and keeps the positions until the user discards them.

### States
`Idle`, `Recording`, `Paused`, `Interrupted`, `StoppedUnsaved` (`Q_ENUM`). Derived from the open session's `state` in the store (`stopped` → `StoppedUnsaved`, no open session → `Idle`); the controller never keeps its own copy as truth.

### Properties (for QML in step 3, defined now)
- `state`;
- `sessionId` (-1 without a session), `startedAt`;
- `recordingTimeBase`: while recording, stretch start − recorded time, so QML ticks the clock itself as now − `recordingTimeBase`; invalid when not recording;
- `recordedMs`: the recorded time folded into the session, for the clock while paused, interrupted or stopped;
- `distanceMeters`;
- `interruptionCause` (the cause string) and `interruptedAt`, set only while interrupted;
- `storeAvailable` (`storeAvailableChanged`: false until the store opens, see above);
- `projectKey`: the loaded project, from `setProject()`.

Notify signals: `stateChanged`, `sessionChanged`, `projectKeyChanged`, `storeAvailableChanged`.

### Methods
- `start( projectKey, layerId )`: refuses if a session is open. Creates the session and its `start` event (origin `app`) in one transaction, then gets a tracking provider from the factory and starts it, which writes `provider_started`. Also refuses if the open session can't be read. If the factory returns no provider or the provider's `start()` fails, the session is discarded at once with `markDiscarded` and a `discard` event (origin `controller`, `{ "reason": "provider_not_started" }`), and `start` returns false: no session is left open, so the user isn't offered recovery for a recording that never began and the next Start isn't refused. If the discard itself fails, the alive check marks the session interrupted instead, so it doesn't stay `recording` without a provider. Step 2 puts the Start checks in front of it.
- `pause()`, `resume()`: forwarded to the tracking provider with origin `app`, only while it is alive and the state matches.
- `stop()`: commands the tracking provider to stop; if the provider refuses (`stop()` returns false, e.g. its state write failed), it logs and returns false at once without waiting, and the provider stays attached. Otherwise it waits until the store shows `stopped`, polling with a `STOP_TIMEOUT_MS` deadline while still processing events other than user input (user input waits until the stop is done). While it waits, every other command and the alive check are refused and logged, so nothing can change the session or release the provider underneath it. The desktop tracking provider has already written it; the platform tracking providers write it from their own process or thread (steps 4–5). On success the controller lets go of the provider; on timeout it logs and keeps it. Saving comes in step 2.
- `resumeInterrupted()`: appends `recovery_choice` with `{ "choice": "resume" }`, gets a new tracking provider from the factory and starts it on the same session (new stretch).
- `stopInterrupted()`: marks the session `stopped` with `markStopped` and a `recovery_choice` `{ "choice": "stop" }` in one transaction, without a final point.
- `discard()`: stops the tracking provider if alive, then `markDiscarded` with `recovery_choice` `{ "choice": "discard" }` if the session was interrupted or a `discard` event otherwise; `markDiscarded` deletes its positions in the same transaction, so a session can't end up discarded with its positions still stored. The session row and its events stay.
- `setProject( projectKey )`: stores the key and emits `projectKeyChanged`; nothing else in step 1.
- `refresh()`: the 1 s poll, also called after every command (see "Reading"). Public so tests can drive it.
- `checkProvider()`: the alive check (see below). Public so tests can drive it.
- `session()` and `provider()`: C++ accessors for tests.

### Reading
- A 1 s timer calls `refresh()` while a session is `recording` or `paused` and the app is `Qt::ApplicationActive`; stopped otherwise. A session in another state changes only through the controller's own commands, which call `refresh()` themselves. One extra `checkProvider()` and `refresh()` on becoming active.
- `refresh()` re-reads the open session, reads new positions with `positionsAfter( lastRowId )` in pages of `POSITIONS_PAGE_SIZE`, and emits the kept ones as `positionsAppended( QVector<Tracking::Position> )` for the step-3 renderer. When the session changes (new or reattached), reading starts again from the first position. If reading the open session fails (e.g. `SQLITE_BUSY` while another process checkpoints), `refresh()` logs it and keeps the last known session and `lastRowId`, so a transient error doesn't flip the state to `Idle` and re-send the whole track on the next good read.
- Every `refresh()` also drains the outbox into `CoreUtils::log( "PositionTracking", "[session <id>] <message> (at <time>)" )`.

### Tracking provider detection and interruption
`checkProvider()` runs on controller construction (app start, before any project is loaded), on every return to the foreground, and after a start whose failed provider couldn't be discarded. It doesn't depend on the loaded project:
1. If the open session is `recording`/`paused` and the controller's tracking provider is alive → keep it and continue.
2. If not alive → `markInterrupted` with the cause from the classifier and an `interruption` event (origin `controller`). Its details hold `cause`, `position_count`, `last_position_time` (if any position exists) and the context flags `battery_optimized` / `power_save` when known; the exit-reason fields are added in step 4. The same data goes to the log.
   - A `recording` session's stretch is closed at the later of the stretch start and the last position in that stretch, not at "now", so the time the app wasn't running doesn't count as recording time.
   - A `paused` session has no open stretch and is marked at "now".
3. If the session is already `interrupted` (the tracking provider or a receiver marked it) or `stopped` → only expose it.

### Cause classification
`InterruptionClassifier::classify( std::optional<InterruptionCause> recordedCause, std::optional<ExitInfo>, ContextFlags )` in `interruptionclassifier.h/.cpp`, pure and fully unit-tested now even though Android exit info only arrives in step 4. `AndroidExitReason` holds the `ApplicationExitInfo.REASON_*` codes; `causeFromExitReason()` maps one code.
1. A cause recorded by the tracking provider wins (anything but `unknown`): `user_close`, `permission_revoked`, `location_off`.
2. Android exit reason (`ApplicationExitInfo.REASON_*`):
   - `CRASH`, `CRASH_NATIVE`, `ANR` → `crash`;
   - `LOW_MEMORY` → `low_memory`;
   - `PACKAGE_UPDATED` → `app_update`;
   - `SIGNALED`, `OTHER`, `EXCESSIVE_RESOURCE_USAGE`, `FREEZER`, `USER_REQUESTED` (without a recorded user close) → `killed_by_system`;
   - `PERMISSION_CHANGE` → `permission_revoked`;
   - `USER_STOPPED` (force stop from Settings) → `user_close`;
   - anything else → `unknown`.
3. Otherwise → `unknown`. The context flags don't change the cause; they are only logged with it.

Reboot is never classified here: the boot receiver records it itself (step 4).

### `ActiveProject` integration (minimal)
- `ActiveProject` constructs the controller in its constructor with the store path and a tracking provider factory returning a `DesktopTrackingProvider` for now, and exposes it as `Q_PROPERTY( TrackingController *trackingController READ trackingController CONSTANT )`.
- It connects `localProjectChanged` to `setProject()`, passing `LocalProject::id()`, or an empty key when no valid project is loaded. Step 1 only stores it; step 3 uses it for the project-opening block and to open the session's project at startup.
- The store path is a new `ActiveProject` constructor parameter, `trackingStorePath`, placed before `parent`. Empty means `TrackingStore::defaultPath()` (`AppDataLocation` + `/tracking/tracking.db`). `main()` passes a temp path (`mm-test-tracking-<pid>/tracking.db` in the system temp directory) when tests run, and tests that construct an `ActiveProject` pass `TestUtils::testTrackingStorePath()`, so no test writes to the real app data.
- The controller's destructor doesn't stop the tracking provider: quitting the app is an interruption (§3), not a Stop.
- The controller isn't recreated when another project is loaded (see "Lifetime").
- No project blocking, no layer resolution, no `PositionTracking/Enabled` check, no QML: step 3 and step 2.

---

## 8. Tests

All new tests are slots in the existing `TestPosition` class ([app/test/testposition.h](../../../app/test/testposition.h)), so they run with `--testPosition` and need no new test class, `MM_TESTS` entry or `inputtests.cpp` branch. The tracking provider and controller tests don't use the app's `PositionKit`: they drive the desktop tracking provider's `SimulatedTrackSource` with `step()` and a fixed seed. Each tracking test opens its own store in a `QTemporaryDir`, so it doesn't depend on the order of the other position tests.

Controller tests give the controller a test factory: it returns a `DesktopTrackingProvider` with the timer off and a fixed seed, and keeps a `QPointer` to it so the test can call `step()`. For the "never starts" case it returns a stub provider whose `start()` fails and whose `isAlive()` is false; for the "refused stop" case, a desktop provider whose `stop()` returns false and writes nothing.

New private slots, grouped by commit:

**Store and rules** (commit 1)
- `testTrackingStoreSchema`: creating a missing file and directory, `user_version` set in the same transaction as the tables, WAL mode set, reopening an existing file without changes, two connections opening a new file at the same time, refusing a newer schema without touching the file, a broken file moved aside and replaced by a fresh store; a boolean column rejects a value other than 0, 1 or (where nullable) NULL.
- `testTrackingStoreSessions`: session round-trip, at most one open session, state transitions and the events they write; timestamps written in the fixed format (including a time with zero milliseconds) and read back as the same UTC `QDateTime`. `openSession( &ok )` and `session( id, &ok )` set `ok` true for an empty result and false when the store isn't open.
- `testTrackingStorePositions`: `positionsAfter` paging by row id.
- `testTrackingStoreOutbox`: `takeOutbox` reads and deletes.
- `testTrackingStoreRetention`: save, discard and project removal delete positions only; `markDiscarded` deletes them itself.
- `testTrackingRules`: filter boundaries, haversine against known distances, recording-clock arithmetic including the interruption-time rule.
- `testTrackingSharedPositions`: every case from §5 (data-driven); kept flags and running distance within 1 mm.
- `testTrackingStoreMultiProcess`: two processes sharing the store, as on Android (see below).
- `testTrackingStorePerformance`: 36 000 positions appended one transaction each, then read back by row id in pages. Assert generous upper bounds and log the actual times, so CI doesn't flake.

**`testTrackingStoreMultiProcess` in detail**

The desktop tracking provider stays in-process (§6), so this test is what covers the Android setup, where the tracking service writes from its own process while the Qt app reads.
- **Writer:** the test binary itself, started with `QProcess` (path from `QCoreApplication::applicationFilePath()`) and a hidden flag: `MerginMaps --trackingStoreWriter <db path> <session id> <count> <interval ms>`. It's found by scanning the raw `argv` at the top of `main()`, before `QgsApplication` is constructed (today `parseArgs` runs after it), then it opens a `TrackingStore`, appends `count` positions through the normal `appendPosition` path, and prints the row id to stdout after each commit. It doesn't use Qt SQL, `PositionKit` or anything else from the app.
- **Concurrent reads:** while the writer runs, the test reads with `positionsAfter` and `session()` on its own connection every few milliseconds. It checks:
  - row ids only increase;
  - the session's distance is never behind the last position read;
  - no read or write fails with `SQLITE_BUSY` (the busy timeout covers it).
- **Kill mid-write:** a second run is killed with `QProcess::kill()` after about half the positions. The test then reopens the store and checks:
  - `PRAGMA integrity_check` is `ok`;
  - every row id the writer printed is in the database (committed means durable);
  - there are no partial rows, and the session's distance matches the last stored position;
  - the session is still `recording`, which is what the controller treats as an orphaned session.
- **Platforms:** desktop only (`QProcess`); skipped with `QSKIP` on Android and iOS builds.

**Desktop tracking provider** (commit 2)
- `testDesktopTrackingProvider`: start → `step()` → pause → resume → `step()` → stop with a fixed seed. The stored positions match the generated ones (ellipsoidal height, UTC timestamps, `kept` per the accuracy pattern), the same seed gives the same track; distance and recording time match the store; stretches increase on resume; `start` writes exactly one `provider_started` with the location source in its details, in the same transaction as the state change.

**Controller** (commit 3)
- `testTrackingControllerLifecycle`: start → pause → resume → stop through the controller; state and properties follow the store. The session has exactly one `start` event (origin `app`), written with the session row, followed by `provider_started`. The controller exists and reads the store with no project set; calling `setProject()` with another key while a session is open doesn't affect the session. With a provider that confirms the stop later, a discard and the alive check during `stop()` are refused. With a provider that refuses the stop, `stop()` returns false well before `STOP_TIMEOUT_MS` and the session stays `recording`. A failed read of the open session (the controller's store connection closed under it) keeps the state and emits no `stateChanged`; the next good read doesn't send the already appended positions again. A provider that never starts: `start()` returns false, the session is `discarded` with `start` and `discard` (reason `provider_not_started`) events, no session is open and the state is `Idle`. A store that can't be opened at construction opens on a later `start()` and emits `storeAvailableChanged`.
- `testTrackingControllerInterruption`: a simulated app restart (the controller and its provider destroyed without stop, then a new controller constructed on the same store) → the new controller marks the session `interrupted`, cause `unknown`, stretch closed at the last position time.
- `testTrackingControllerRecovery`: `resumeInterrupted` (new stretch), `stopInterrupted`, `discard`, and their recovery-choice events.
- `testInterruptionClassifier`: a recorded cause wins over exit info; every exit-reason mapping.
- `testTrackingControllerDiagnostics`: outbox drained into the log (temp log file checked as `testCoreUtils` does); no coordinates in any event `details` or log line (assert on a known coordinate string).

---

## 9. Branch and commits

A new branch from `dev/position-tracking-v2` (name to be agreed, e.g. `feature/tracking-store-controller`), with one pull request targeting `dev/position-tracking-v2`. Commits on that branch, in order:

0. **Plan:** this document, committed first, so the pull request starts with the plan and reviewers can comment on it before the code arrives.
1. **Store and rules:** `trackingtypes`, `trackingrules`, `trackingstore`, SQLite link, shared test positions with their expected values, the `--trackingStoreWriter` helper mode in `main()`, store and rules tests in `TestPosition`.
2. **Desktop tracking provider:** tracking provider interface, `DesktopTrackingProvider`, tracking provider tests in `TestPosition`.
3. **Controller:** `TrackingController`, `InterruptionClassifier`, outbox draining, `ActiveProject` ownership, controller tests in `TestPosition`.

Each implementation commit builds on all platforms (the new code has no platform `#ifdef`s yet) and passes the existing tests, so the branch stays usable after every commit.

---

## 10. Done when

- The plan commit and the three implementation commits are on the step 1 branch, and its pull request is merged into `dev/position-tracking-v2`.
- `testPosition`, with the new tracking slots, runs in CI on desktop and passes, including the performance test.
- On a desktop build, with the desktop tracking provider's internal simulation, a session can be started, paused, resumed, interrupted (by killing the app) and recovered, with the right rows in the store and lines in the diagnostic log.
- The schema reference and the enum strings are written down in the store commit's message, ready for the Android and iOS tracking providers.

---

## 11. Decisions

Resolved on 2026-12-17:

1. **Unknown accuracy:** fixes with missing or zero `h_acc` are stored in the database with `kept = 0`, so they never count towards the line or the distance.
2. **Distance formula:** haversine on the mean Earth radius on all platforms; the small difference to `$length` is accepted.
3. **Project key:** whatever `Project::id()` / `LocalProject::id()` returns.
4. **Force stop (`USER_STOPPED`):** mapped to `user_close`; there's no separate `force_stopped` cause.
5. **Store access thread:** everything stays on the main thread for now, including the desktop tracking provider's writes. Moving writes to a worker thread is a later optimisation, if the performance test or the field tests show a need.

Resolved on 2026-12-21:

6. **Desktop position source:** the desktop tracking provider generates positions with its own `SimulatedTrackSource` and doesn't listen to `PositionKit` (§6).
