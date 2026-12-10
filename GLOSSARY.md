# Oxide

Oxide is a launcher and desktop environment for reMarkable e-ink tablets. It provides application management, system integration, and a user interface layer built on Qt/QML and D-Bus.

> **Audience**: This glossary is written primarily for an AI agent working on the Oxide codebase. It is also useful for human contributors and maintainers.

---

## Language

**AppItem**:
The QML/C++ model object (`AppItem`) representing an **Application** in the launcher's UI list (**AppListModel**).
_Avoid_: list item, model item

**AppListModel**:
The `QAbstractListModel` subclass (`AppListModel`) that holds the sorted, filtered list of **App Items** for the launcher UI.
_Avoid_: app model, launcher model

**Application**:
A registrable unit of software with metadata (name, display name, description, icon, binary path, type, permissions, flags) that Oxide can launch, pause, resume, and track.
_Avoid_: App, program, executable

**Application Lifecycle Scripts**:
Optional scripts specified in the **Application Registration** under `events.pause`, `events.resume`, and `events.stop`.
_Avoid_: lifecycle hooks, pause/resume scripts

**Application Registration**:
A JSON file (conventionally in `/home/root/.local/share/applications/`) describing an **Application**'s properties.
_Avoid_: desktop file, manifest, app descriptor

**Application State**:
Per-application state: `Inactive` (not running), `InForeground` (running with focus), `InBackground` (running without focus), `Paused`.
_Avoid_: app status, process state

**Application Type**:
One of `Foreground` (only runs in foreground, one at a time), `Background` (only runs in background, no UI focus, service-like), or `Backgroundable` (can be moved between foreground and background by the system).
_Avoid_: app mode, run type

**Auto-Start Application**:
An **Application** with the `autoStart` flag in its registration's `flags` array (checked via `Application::autoStart()`).
_Avoid_: autostart app

**Background Application**:
An **Application** of type `Background`; runs without UI focus and can persist across **Foreground Application** switches. May still draw to screen but is not the primary interaction target.
_Avoid_: daemon, service

**Backgroundable Application**:
An **Application** of type `Backgroundable`; can be moved between foreground and background.
_Avoid_: flexible app

**Blight**:
Codename for the display server executable/folder. Runs as root via systemd, starts before Tarnish. Provides the `codes.eeems.blight1.Compositor` D-Bus interface for surface/input/output management on the e-ink display.
_Avoid_: display server (too generic), compositor (the interface name)

**Client Buffer**:
The client buffer is the `SegmentedRingBuffer` on `Connection`. It holds message frames for a client. It takes a frame when the wire ring (`buffer1`) is full. The flush thread drains the buffer verbatim. It consumes a frame only after the wire write, so occupancy covers frames still in flight. Capacity is fixed at 1 MiB (256 slots × 4 KiB).
_Avoid_: staging buffer, staging ring

**Current Application**:
The **Foreground Application** currently holding input focus.
_Avoid_: focused app, frontmost app

**Display Server / Compositor**:
The `codes.eeems.blight1.Compositor` D-Bus interface (provided by **Blight**) managing surfaces, input, and output on the e-ink display. Qt applications integrate via the **libblight QPA** (Qt Platform Abstraction) in `shared/qpa/`, built on **libblight** and **libblight-protocol**. Apps request surfaces, provide buffers, raise/lower surfaces, request focus, and read input event buffers when focused.
_Avoid_: blight, wayland, x11

**Foreground Application**:
An **Application** of type `Foreground`; only one can be active at a time. The **Apps** service tracks the **Current Application** (the foreground app with focus).
_Avoid_: front app, active app

**Frontlight**:
The e-ink display's built-in illumination, controlled via `codes.eeems.oxide1.Frontlight`.
_Avoid_: backlight, light

**General API**:
The `codes.eeems.oxide1.General` D-Bus interface. Entry point for service discovery: clients call `requestAPI("power")`, `requestAPI("apps")`, etc., to get a D-Bus object path for a specific interface.
_Avoid_: service registry, broker

**Hidden Application**:
An **Application** with `hidden = true` or the `hidden.launcher` flag; excluded from the launcher UI but still registered with **Apps**.
_Avoid_: invisible app, concealed app

**Launcher Startup Application**:
A user-selected **Application** (stored in **Shared Settings** as `autoStartApplication`) that the **Oxide** launcher launches automatically when its UI becomes visible. Distinct from **Tarnish**'s `startupApplication`.
_Avoid_: launcher default app, launcher autostart

**Lockscreen Application**:
The **Default Application** shown when the device is locked.
_Avoid_: lock app, locker

**Notification**:
A transient message shown to the user, managed by the `codes.eeems.oxide1.Notifications` service (provided by **Tarnish**) and the `Notification` interface.
_Avoid_: alert, toast

**Oxide**:
The project name for the launcher and its core library (`liboxide`). Also the codename for the launcher executable/folder.
_Avoid_: launcher (as a synonym for the project name)

**Permission**:
A string identifier granted to an **Application** (e.g., `network`, `bluetooth`) controlling access to privileged D-Bus APIs.
_Avoid_: capability, privilege

**Process Manager Application**:
The **Default Application** used to manage processes (`processManagerApplication` property).
_Avoid_: process manager, task manager

**Startup Application**:
The **Default Application** launched after the lockscreen finishes (if configured).
_Avoid_: boot app, autostart app

**Swipe**:
A directional gesture from a screen edge inwards. Directions: `Left` (left edge → right, emits `leftAction`, default: back/previous app), `Right` (right edge → left, emits `rightAction`, default: screenshot), `Up` (bottom edge → up, emits `bottomAction`, default: task switcher), `Down` (top edge → down, emits `topAction`, default: toggle gestures on/off).
_Avoid_: gesture, drag

**System Application**:
An **Application** with `systemApp = true`.
_Avoid_: built-in app, stock app

**Tarnish**:
Codename for the system service executable/folder.
_Avoid_: system service (too generic), Apps service (only one interface)

**Task Switcher Application**:
The **Default Application** invoked to switch between running **Applications** .
_Avoid_: switcher, app switcher

**Transient Application**:
An **Application** with `transient = true`; not a persistently registered app. Created in-memory when launched, removed from memory when closed. Used for: (1) **Forking Applications** — each launch creates a transient instance to allow multiple concurrent instances; (2) argument-passing — a transient instance receives an argument and forwards it to the primary instance.
_Avoid_: temporary app, ephemeral app
