// PinPix KWin helper script (Phase 1)
//
// Responsibilities:
//   1) Push window snapshots (id/geometry/stacking order/state) to the pinpix process;
//   2) Exclude only PinPix overlays, pins, tooltips, and recording indicators from capture; keep normal windows
//      (Phase 0 verified: layer-shell overlays get captured by CaptureArea,
//       whereas setting w.excludeFromCapture = true hides them from capture).
//
// Loaded by pinpix via org.kde.kwin.Scripting.loadScript and unloaded on exit.
// Read-only window state inspection + only sets excludeFromCapture on our own windows; never alters user layouts.

const SERVICE = "__PINPIX_SERVICE__"; // Replaced by PinPix with org.pinpix.PinPix.p<pid> when writing the script
const OWN_PID = Number("__PINPIX_PID__");
const PATH = "/KWinBridge";
const IFACE = "org.pinpix.KWinBridge";

var lastSnapshot = "";

// Persistent self-exclusion: must mark not only existing windows, but also newly created ones (e.g.
// newly created overlays not yet shown), otherwise the first capture would include the overlay.
var excludeState = { active: false, match: "pinpix", value: true };

function isOwnWindow(window) {
    // Wayland PID comes from the client connection; separate instances sharing a desktop file must not affect each other.
    const pid = Number(window.pid);
    if (pid > 0)
        return pid === OWN_PID;
    // Without a PID, match only the exact desktop filename (also handles absolute paths).
    const appId = appIdOf(window);
    const name = appId.slice(appId.lastIndexOf("/") + 1);
    return name === excludeState.match || name === excludeState.match + ".desktop";
}

function isCaptureOverlay(window) {
    if (!window || !isOwnWindow(window))
        return false;
    // The auxiliary layer-shell surfaces use namespace "on-screen-display".
    // Named titles also cover the non-Wayland fallback, without excluding menus.
    const title = String(window.caption || "");
    return boolOf(window, "onScreenDisplay", false)
        || ["pinpix-overlay", "pinpix-pin", "pinpix-toast", "pinpix-recording",
            "pinpix-scroll-preview", "pinpix-scroll-border"].indexOf(title) >= 0;
}

function applyExcludeTo(window) {
    if (!excludeState.active || !window || window.deleted || !isOwnWindow(window))
        return false;
    const excluded = excludeState.value && isCaptureOverlay(window);
    try {
        // Explicitly clear old blanket exclusion on settings, editors and menus.
        if (!!window.excludeFromCapture !== excluded)
            window.excludeFromCapture = excluded;
        return true;
    } catch (e) {
        print("[pinpix] Failed to set excludeFromCapture: " + e);
        return false;
    }
}

function rectOf(getter) {
    try {
        const g = getter();
        if (!g)
            return null;
        return { x: g.x, y: g.y, width: g.width, height: g.height };
    } catch (e) {
        return null;
    }
}

function boolOf(w, name, fallback) {
    try {
        const value = w[name];
        return (value === undefined || value === null) ? fallback : !!value;
    } catch (e) {
        return fallback;
    }
}

function appIdOf(w) {
    try {
        return String(w.desktopFileName || w.resourceClass || w.resourceName || "");
    } catch (e) {
        return "";
    }
}

function isVisibleHere(w) {
    if (w.hidden || w.minimized)
        return false;
    // Empty list means all desktops or activities. KWin 6.8 also supports per-output virtual desktop switching.
    const activities = w.activities;
    const activity = workspace.currentActivity;
    if (activity && activities && activities.length && activities.indexOf(activity) < 0)
        return false;
    const desktops = w.desktops;
    if (!desktops || !desktops.length)
        return true;
    let current = workspace.currentDesktop;
    if (w.output && typeof workspace.currentDesktopForScreen === "function")
        current = workspace.currentDesktopForScreen(w.output) || current;
    if (!current)
        return true;
    for (let i = 0; i < desktops.length; i++) {
        const desktop = desktops[i];
        if (desktop === current || (desktop && current.id && desktop.id === current.id))
            return true;
    }
    return false;
}

// workspace.stackingOrder is absent in some KWin versions -> fall back to -1 (caller falls back to list order)
function stackIndexMap() {
    const map = {};
    try {
        const order = workspace.stackingOrder;
        if (order && order.length) {
            for (let i = 0; i < order.length; i++) {
                const w = order[i];
                if (w && w.internalId)
                    map[String(w.internalId)] = i;
            }
        }
    } catch (e) {
    }
    return map;
}

function publishSnapshot(requestId) {
    const list = workspace.windowList();
    const stack = stackIndexMap();
    const windows = [];
    for (let i = 0; i < list.length; i++) {
        const w = list[i];
        if (!w || w.deleted)
            continue;
        let id = "";
        try { id = String(w.internalId); } catch (e) { id = ""; }
        if (!id)
            continue;
        let pid = 0;
        try { pid = Number(w.pid); } catch (e) { pid = 0; }
        let title = "";
        try { title = String(w.caption || ""); } catch (e) { title = ""; }
        let active = false;
        try { active = !!w.active; } catch (e) { active = false; }
        let excluded = false;
        try { excluded = !!w.excludeFromCapture; } catch (e) { excluded = false; }
        windows.push({
            id: id,
            pid: pid,
            appId: appIdOf(w),
            title: title,
            frame: rectOf(function () { return w.frameGeometry; }),
            client: rectOf(function () { return w.clientGeometry; }),
            stackIndex: (stack[id] === undefined ? -1 : stack[id]),
            active: active,
            minimized: boolOf(w, "minimized", false),
            normal: boolOf(w, "normalWindow", false) || boolOf(w, "dialog", false)
                || boolOf(w, "popupMenu", false) || boolOf(w, "dropdownMenu", false)
                || boolOf(w, "appletPopup", false),
            visible: isVisibleHere(w),
            excludedFromCapture: excluded,
            captureOverlay: isCaptureOverlay(w)
        });
    }
    // Sample global logical cursor coordinates only with existing snapshots to avoid sending window lists on every move.
    const snapshot = { windows: windows };
    const cursor = workspace.cursorPos;
    if (cursor && Number.isInteger(cursor.x) && Number.isInteger(cursor.y))
        snapshot.cursor = { x: cursor.x, y: cursor.y };
    const json = JSON.stringify(snapshot);
    // Explicit refresh must reply even when unchanged; request seq is excluded from event snapshot deduplication.
    if (!requestId && json === lastSnapshot)
        return;
    lastSnapshot = json;
    if (requestId)
        snapshot.requestId = requestId;
    callDBus(SERVICE, PATH, IFACE, "Publish", requestId ? JSON.stringify(snapshot) : json);
}

const snapshotTimer = new QTimer();
snapshotTimer.interval = 120;
snapshotTimer.singleShot = true;
snapshotTimer.timeout.connect(publishSnapshot);

function scheduleSnapshot() {
    snapshotTimer.start();
}

function handleCommand(text) {
    if (!text)
        return;
    let cmd = null;
    try {
        cmd = JSON.parse(text);
    } catch (e) {
        print("[pinpix] Failed to parse command: " + e);
        return;
    }
    if (cmd.action === "exclude-from-capture") {
        excludeState.active = true;
        excludeState.match = String(cmd.match || "pinpix");
        excludeState.value = cmd.value !== false;
        const list = workspace.windowList();
        let changed = 0;
        for (let i = 0; i < list.length; i++) {
            if (applyExcludeTo(list[i]))
                changed++;
        }
        print("[pinpix] exclude-from-capture value=" + excludeState.value + " changed=" + changed);
        if (!cmd.requestId) {
            // Keep original throttling behavior when toggling exclusion standalone.
            lastSnapshot = "";
            scheduleSnapshot();
            return;
        }
    } else if (cmd.action !== "snapshot") {
        print("[pinpix] Unknown command: " + cmd.action);
        return;
    }
    publishSnapshot(cmd.requestId);
}

const commandTimer = new QTimer();
commandTimer.interval = 50;
commandTimer.singleShot = false;
let pollInFlight = false;
commandTimer.timeout.connect(function () {
    if (pollInFlight)
        return;
    pollInFlight = true;
    callDBus(SERVICE, PATH, IFACE, "TakeCommand", function (text) {
        pollInFlight = false;
        if (text)
            handleCommand(text);
    });
});
commandTimer.start();

function watchWindow(w) {
    if (!w)
        return;
    // Newly appearing windows (including our overlays/popups) must also receive self-exclusion automatically
    applyExcludeTo(w);
    const hook = function () { applyExcludeTo(w); scheduleSnapshot(); };
    const names = ["captionChanged", "desktopFileNameChanged", "activeChanged", "minimizedChanged",
                   "hiddenChanged", "desktopsChanged", "activitiesChanged", "outputChanged",
                   "stackingOrderChanged", "clientGeometryChanged",
                   "fullScreenChanged", "skipTaskbarChanged", "maximizedChanged",
                   "frameGeometryChanged", "excludeFromCaptureChanged"];
    for (let i = 0; i < names.length; i++) {
        try {
            if (w[names[i]])
                w[names[i]].connect(hook);
        } catch (e) {
        }
    }
}

const initial = workspace.windowList();
for (let i = 0; i < initial.length; i++)
    watchWindow(initial[i]);

workspace.windowAdded.connect(function (w) {
    watchWindow(w);
    scheduleSnapshot();
});
workspace.windowRemoved.connect(scheduleSnapshot);
workspace.windowActivated.connect(scheduleSnapshot);
workspace.currentDesktopChanged.connect(scheduleSnapshot);
workspace.currentActivityChanged.connect(scheduleSnapshot);

// Heartbeat: hover hit-testing needs fresh snapshots; resend every 1s as a fallback
const heartbeat = new QTimer();
heartbeat.interval = 1000;
heartbeat.singleShot = false;
heartbeat.timeout.connect(function () {
    lastSnapshot = "";
    publishSnapshot();
});
heartbeat.start();

publishSnapshot();
print("[pinpix] KWin helper script loaded");
