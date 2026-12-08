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

**Apps**:
The D-Bus interface `codes.eeems.oxide1.Apps` (provided by **Tarnish**) that owns the registry of all **Applications**, tracks their lifecycle (**runningApplications**, **pausedApplications**, **previousApplications**), and emits signals on registration, launch, pause, resume, and exit. The launcher maintains its own local QML `state` property (`loading`, `loaded`, `itemInfo`, `calendar`) and calls `startup()` before `refreshApps()`.
_Avoid_: app manager, app registry

**Application**:
A registrable unit of software with metadata (name, display name, description, icon, binary path, type, permissions, flags) that Oxide can launch, pause, resume, and track. Represented by the D-Bus interface `codes.eeems.oxide1.Application`.
_Avoid_: App, program, executable

**Application Installation**:
Placing an **Application**'s files (binary, registration JSON, icons) on the filesystem. Typically done by a package manager (e.g., `opkg`). Separate from **Application Registration**, which tells **Tarnish** the app exists. Registration can also be done programmatically via the **Apps** API (in-memory only, not persisted to disk).
_Avoid_: app install, deployment

**Application Lifecycle Scripts**:
Optional scripts specified in the **Application Registration** under `events.pause`, `events.resume`, and `events.stop` (mapping to the corresponding D-Bus properties). **Tarnish** invokes them at the corresponding lifecycle transitions: `events.pause` before pausing (for both **Foreground** and **Backgroundable** apps), `events.resume` before resuming, `events.stop` before termination. `events.pause` and `events.resume` run via `system()`; `events.stop` runs via `QProcess::execute()`. **No timeout** — a stalled script blocks the lifecycle transition indefinitely.
_Avoid_: lifecycle hooks, pause/resume scripts

**Application Registration**:
A JSON file (conventionally in `/home/root/.local/share/applications/`) describing an **Application**'s properties. Validated before being registered with **Tarnish** via `Apps.registerApplication`. Registration records metadata in Tarnish's in-memory cache; it is not installation (which places files on disk). The schema is defined in `interfaces/application.xml` and `interfaces/appsapi.xml`.
_Avoid_: desktop file, manifest, app descriptor

**Application State**:
Per-application state: `Inactive` (not running), `InForeground` (running with focus), `InBackground` (running without focus), `Paused` (stopped process state: successful SIGUSR2 acknowledgement leaves a Backgroundable app InBackground, while Foreground apps receive SIGSTOP directly). Tracked in **Apps** `runningApplications` (InForeground + InBackground) vs `pausedApplications` (Paused).
_Avoid_: app status, process state

**Application Type**:
One of `Foreground` (only runs in foreground, one at a time), `Background` (only runs in background, no UI focus, service-like), or `Backgroundable` (can be moved between foreground and background by the system).
_Avoid_: app mode, run type

**Auto-Start Application**:
An **Application** with the `autoStart` flag in its registration's `flags` array (checked via `Application::autoStart()`). **Tarnish** launches all such apps at boot (multiple allowed). The **Startup Application** is a single designated app launched after the lockscreen.
_Avoid_: autostart app

**Background Application**:
An **Application** of type `Background`; runs without UI focus and can persist across **Foreground Application** switches. May still draw to screen but is not the primary interaction target.
_Avoid_: daemon, service

**Backgroundable Application**:
An **Application** of type `Backgroundable`; can be moved between foreground and background. The move is initiated by **Tarnish** via a `SIGUSR2` (background) / `SIGUSR1` (foreground) handshake: Tarnish sends the signal, the app must acknowledge by sending the same signal back. On background timeout, Tarnish force-pauses the app by sending `SIGSTOP`. On foreground timeout, Tarnish logs a warning and continues focusing the app (handled by `Application::uninterruptApplication()`).
_Avoid_: flexible app

**Blight**:
Codename for the display server executable/folder. Runs as root via systemd, starts before Tarnish. Provides the `codes.eeems.blight1.Compositor` D-Bus interface for surface/input/output management on the e-ink display.
_Avoid_: display server (too generic), compositor (the interface name)

**Config Migration**:
One-time migration from legacy `oxide.conf` files (`/home/root/.config/oxide.conf`, `/opt/etc/oxide.conf`, `/etc/oxide.conf`, INI format) to **Shared Settings** on first `Controller` construction. Migrates `columns` and `autoStartApplication`. Settings writes and file removal are unchecked; not unconditionally idempotent. Legacy files are not guaranteed deleted after migration; a later `Controller` construction may reread them and overwrite newer settings if removal failed.
_Avoid_: settings migration, oxide.conf migration

**Current Application**:
The **Foreground Application** currently holding input focus, exposed as `currentApplication` on the **Apps** interface.
_Avoid_: focused app, frontmost app

**Default Application**:
An **Application** designated for a system role: `startupApplication`, `lockscreenApplication`, `processManagerApplication`, `taskSwitcherApplication`. Configured via `setDefaultApplication` on **Apps**.
_Avoid_: system app, default handler

**Device Settings**:
A utility class (`Oxide::DeviceSettings`) providing hardware-specific information: display dimensions, panel type, frontlight capabilities, and other device properties needed for applications to adapt. Not a `QSettings`-backed store — it reads from sysfs/device files.
_Avoid_: hardware config, system settings

**Display Server / Compositor**:
The `codes.eeems.blight1.Compositor` D-Bus interface (provided by **Blight**) managing surfaces, input, and output on the e-ink display. Qt applications integrate via the **libblight QPA** (Qt Platform Abstraction) in `shared/qpa/`, built on **libblight** and **libblight-protocol**. Apps request surfaces, provide buffers, raise/lower surfaces, request focus, and read input event buffers when focused. **Tarnish** coordinates surface focus changes (via privileged system connection to Blight) when the **Task Switcher** moves apps between foreground/background.
_Avoid_: blight, wayland, x11

**Flag**:
A free-form string tag on an **Application** (e.g., `hidden.launcher`, `hidden.taskbar`, `preload.library`) used for policy decisions by the launcher or **Tarnish**. Exposed via the `flags` property.
_Avoid_: tag, attribute

**Foreground Application**:
An **Application** of type `Foreground`; only one can be active at a time. The **Apps** service tracks the **Current Application** (the foreground app with focus).
_Avoid_: front app, active app

**Frontlight**:
The e-ink display's built-in illumination, controlled via `codes.eeems.oxide1.Frontlight` (brightness 0–100, `extraBrightness` boolean for high-brightness mode). No color temperature control. Settings persisted in **Shared Settings**/**Device Settings**. No auto-brightness.
_Avoid_: backlight, light

**General (API Broker)**:
The `codes.eeems.oxide1.General` D-Bus interface. Entry point for service discovery: clients call `requestAPI("power")`, `requestAPI("apps")`, etc., to get a D-Bus object path for a specific interface. The launcher waits for General to appear on the system bus at startup.
_Avoid_: service registry (that's what it does, not what it's called)

**Hidden Application**:
An **Application** with `hidden = true` or the `hidden.launcher` flag; excluded from the launcher UI but still registered with **Apps**. The launcher and lockscreen themselves are **Foreground** apps that are hidden from the launcher UI (they don't appear in their own app list).
_Avoid_: invisible app, concealed app

**Icon Spec**:
A string format `[theme:][context:]name-size` (e.g., `oxide:splash:xochitl-702`) resolved to an icon file path.
_Avoid_: icon name, icon string

**Launcher Startup Application**:
A user-selected **Application** (stored in **Shared Settings** as `autoStartApplication`) that the **Oxide** launcher launches automatically when its UI becomes visible (after lockscreen unlock). Distinct from **Tarnish**'s `startupApplication` (which is the Oxide launcher itself). Boot sequence: Tarnish launches Oxide → Oxide launches its `autoStartApplication`.
_Avoid_: launcher default app, launcher autostart

**Lockscreen Application**:
The **Default Application** shown when the device is locked (`lockscreenApplication` property). Hidden from the launcher UI but accessible via lock action.
_Avoid_: lock app, locker

**Lockscreen Integration Flow**:
On resume, if `System.lockOnSuspend = true`, **Tarnish** launches the **Lockscreen Application** before returning focus to the previous foreground app. **Tarnish**'s `SystemAPI::lockTimeout()` brings the lockscreen forward; the lockscreen returns to the previous application only after a successful PIN check when a PIN is configured. When the configured PIN is blank, the lockscreen calls `previousApplication()` without a PIN check.
_Avoid_: lock flow, suspend resume lock

**Notification**:
A transient message shown to the user, managed by the `codes.eeems.oxide1.Notifications` service (provided by **Tarnish**) and the `Notification` interface. Actions (buttons) can execute arbitrary callbacks, including launching **Applications**. **Not persisted across reboots** (in-memory only). On the display, they auto-dismiss after a timeout but remain in the notifications menu until dismissed by the user or **Tarnish** restarts.
_Avoid_: alert, toast

**Oxide**:
The project name for the launcher and its core library (`liboxide`). Also the codename for the launcher executable/folder.
_Avoid_: launcher (as a synonym for the project name)

**Permission**:
A string identifier granted to an **Application** (e.g., `network`, `bluetooth`) controlling access to privileged D-Bus APIs. Enforced by the service providing the API. Exposed via the `permissions` property.
_Avoid_: capability, privilege

**Power**:
The D-Bus interface `codes.eeems.oxide1.Power` (provided by **Tarnish**) exposing battery state (level, charging, temperature), charger state. Emits `batteryWarning` (missing battery information or a status/health warning) and `batteryAlert` (health or temperature alert).
_Avoid_: battery service, power manager

**Previous Applications**:
A per-session, in-memory list (`previousApplications` on **Apps**) tracking the chain of launched applications for back-navigation. When app A launches app B, closing B returns to A. Not persisted across reboots. No fixed limit. Not used for "recent apps" UI — used for launch-chain back navigation.
_Avoid_: recent apps, history

**Process Manager Application**:
The **Default Application** used to manage processes (`processManagerApplication` property).
_Avoid_: process manager, task manager

**Registration Validation**:
Validation returns `ValidationError` with levels: `Hint`/`Deprecation`/`Warning` (allow registration, log only) vs `Error`/`Critical` (block registration). Required fields: `name`, `displayName`, `bin`, `type`. Optional: `description`, `icon`, `permissions[]`, `flags[]`, `autoStart`, `onPause`/`onResume`/`onStop`, `hidden`, `transient`, `systemApp`, `forking`. Unique `name` enforced.
_Avoid_: validation rules, schema validation

**Signal (Application)**:
A D-Bus signal emitted by an **Application** on lifecycle events: `launched`, `paused`, `resumed`, `unregistered`, `exited`, plus property-change signals.
_Avoid_: event, notification

**Signal (System)**:
A D-Bus signal emitted by the **System** interface on hardware events: `leftAction`, `homeAction`, `rightAction`, `powerAction`, `bottomAction`, `topAction`, `deviceSuspending`, `deviceResuming`, `swipeLengthChanged`, `swipeEnabledChanged`, `landscapeChanged`.
_Avoid_: hardware event, button press

**Sleep Inhibited** / **Power-Off Inhibited**:
Global inhibition state tracked by **Tarnish** via D-Bus connection lifetime. Any caller can `inhibitSleep()`/`inhibitPowerOff()` (identified by D-Bus sender); the action is blocked while any inhibitor exists. Auto-released when the inhibiting app's D-Bus connection closes (app exit/crash). Not a simple refcount — any inhibitor blocks the action entirely.
_Avoid_: wake lock, no-sleep, shutdown block

**Startup Application**:
The **Default Application** launched after the lockscreen finishes (if configured). Usually set to the **Oxide** launcher. Distinct from **Auto-Start Applications**.
_Avoid_: boot app, autostart app

**Swipe**:
A directional gesture from a screen edge inwards, configurable via `setSwipeEnabled`/`setSwipeLength` on **System**. Directions: `Left` (left edge → right, emits `leftAction`, default: back/previous app), `Right` (right edge → left, emits `rightAction`, default: screenshot), `Up` (bottom edge → up, emits `bottomAction`, default: task switcher), `Down` (top edge → down, emits `topAction`, default: toggle gestures on/off). Also `homeAction` (home button/gesture) and `powerAction` (power button). Global settings; apps can change via API but affects all.
_Avoid_: gesture, drag

**System**:
The D-Bus interface `codes.eeems.oxide1.System` (provided by **Tarnish**) managing device-wide policies: auto-sleep, auto-lock, sleep/power-off inhibition, swipe gestures, landscape orientation, and power actions (suspend, power off, reboot).
_Avoid_: system service, device manager

**System Application**:
An **Application** with `systemApp = true`; part of the base system image, not user-installable.
_Avoid_: built-in app, stock app

**Tarnish**:
Codename for the system service executable/folder. Runs as root via systemd. Provides the `codes.eeems.oxide1` D-Bus service with interfaces: **General** (API broker), **Apps** (application registry), **System** (device policies), **Power** (battery/charger/frontlight), **Notifications**, **Screen**, **Wifi**, and object interfaces **Application**, **BSS**, **Network**, **Notification**, **Screenshot**. Also provides **Frontlight** as a separate interface on the same service.
_Avoid_: system service (too generic), Apps service (only one interface)

**Tarnish Cache**:
An in-memory cache inside **Tarnish** that stores validated **Application Registrations** for fast lookup by the **Apps** D-Bus interface. Populated via `addToTarnishCache` (validates JSON, then calls `Apps.registerApplication`). Not persisted across reboots.
_Avoid_: app cache, registration cache

**Task Switcher Application**:
The **Default Application** invoked to switch between running **Applications** (`taskSwitcherApplication` property). Used for user-initiated foreground/background moves of **Backgroundable** apps.
_Avoid_: switcher, app switcher

**Taskbar-Hidden Application**:
An **Application** with a flag (e.g., `hidden.taskbar`) that hides it from the task switcher/taskbar but not necessarily from the launcher.
_Avoid_: taskbar-hidden

**Transient Application**:
An **Application** with `transient = true`; not a persistently registered app. Created in-memory when launched, removed from memory when closed. Used for: (1) **Forking Applications** — each launch creates a transient instance to allow multiple concurrent instances; (2) argument-passing — a transient instance receives an argument and forwards it to the primary instance. Excluded from **Previous Applications** history.
_Avoid_: temporary app, ephemeral app

**Validation Error**:
A structured error with a level (`Hint`, `Deprecation`, `Warning`, `Error`, `Critical`) and message, returned when validating an **Application Registration**.
_Avoid_: validation warning, registration error

**Xochitl Settings**:
Settings specific to the stock reMarkable UI (`xochitl`), read via `Oxide::XochitlSettings` (a `QSettings` wrapper) for compatibility — primarily to discover the user's default application preferences.
_Avoid_: xochitl config