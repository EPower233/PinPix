// Exercise the shipped KWin script without desktop capture or live D-Bus.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const signal = () => {
    const listeners = [];
    return { connect(fn) { listeners.push(fn); }, emit(...args) { listeners.forEach(fn => fn(...args)); } };
};
const ownPid = 3456;
const service = 'org.pinpix.PinPix.p' + ownPid;
const source = fs.readFileSync(process.argv[2], 'utf8')
    .replace('__PINPIX_SERVICE__', service).replace('__PINPIX_PID__', String(ownPid));
let nextId = 0;
const makeWindow = (appId, properties = {}) => ({
    desktopFileName: appId, internalId: String(++nextId),
    caption: '', normalWindow: true, hidden: false, pid: ownPid,
    desktops: [], activities: [], hiddenChanged: signal(), minimizedChanged: signal(),
    desktopsChanged: signal(), activitiesChanged: signal(), outputChanged: signal(),
    frameGeometry: { x: 0, y: 0, width: 100, height: 100 },
    clientGeometry: { x: 0, y: 0, width: 100, height: 100 },
    excludeFromCapture: false, captionChanged: signal(), ...properties,
});
const settings = makeWindow('pinpix', { caption: 'PinPix 设置', excludeFromCapture: true });
const menu = makeWindow('pinpix', { normalWindow: false, popupMenu: true });
const editor = makeWindow('pinpix', { caption: 'PinPix 编辑器', excludeFromCapture: true });
const overlay = makeWindow('pinpix', { normalWindow: false, onScreenDisplay: true });
const pin = makeWindow('pinpix', { normalWindow: false, onScreenDisplay: true });
const dialog = makeWindow('pinpix', { normalWindow: false, dialog: true });
const external = makeWindow('pinpix-probe-window', { pid: 0, onScreenDisplay: true });
const otherInstance = makeWindow('pinpix', { pid: ownPid + 1, onScreenDisplay: true });
const layer = makeWindow('', { onScreenDisplay: true });
const fullPath = makeWindow('/usr/share/applications/pinpix.desktop', { pid: 0, caption: 'pinpix-pin' });
const unknown = makeWindow('pinpix.unrelated', { pid: -1, onScreenDisplay: true });
const desk1 = { id: 'desktop-1' };
const desk2 = { id: 'desktop-2' };
const local = makeWindow('viewer', { pid: 87, desktops: [{ ...desk1 }], activities: ['work', 'art'] });
const windows = [];
let snapshot;
let snapshotTimer;
let commandTimer;
let command;
let published = 0;
const context = vm.createContext({
    workspace: {
        windowList: () => windows, stackingOrder: windows,
        windowAdded: signal(), windowRemoved: signal(), windowActivated: signal(),
        currentDesktop: desk1, currentActivity: 'work',
        currentDesktopForScreen: output => output.desktop,
        currentDesktopChanged: signal(), currentActivityChanged: signal(),
    },
    QTimer: function () {
        this.timeout = signal();
        this.start = () => {
            if (this.singleShot) snapshotTimer = this;
            else if (this.interval === 50) commandTimer = this;
        };
    },
    callDBus(_service, _path, _iface, method, value) {
        assert.equal(_service, service);
        assert.equal(_path, '/KWinBridge');
        assert.equal(_iface, 'org.pinpix.KWinBridge');
        if (method === 'Publish') {
            published++;
            snapshot = JSON.parse(value);
        } else if (method === 'TakeCommand') {
            const text = command;
            command = undefined;
            value(text);
        } else assert.fail('Unexpected bridge call ' + method);
    },
    print() {},
});
vm.runInContext(source, context);
assert.deepEqual(snapshot, { windows: [] }, 'empty workspaces must publish immediately');
function pollRefresh(requestId, extra = {}) {
    const before = published;
    command = JSON.stringify({ action: 'snapshot', requestId, ...extra });
    commandTimer.timeout.emit();
    assert.equal(published, before + 1, 'one poll must publish immediately without an event or heartbeat');
    assert.equal(snapshot.requestId, requestId);
}
pollRefresh('1');
pollRefresh('2');
assert.deepEqual(snapshot.windows, [], 'an unchanged empty desktop still needs a reply');
vm.runInContext('publishSnapshot()', context);
assert.equal(published, 3, 'a reply must not defeat ordinary event deduplication');
context.workspace.cursorPos = { x: -1, y: 0 };
pollRefresh('3');
assert.deepEqual(snapshot.cursor, context.workspace.cursorPos, 'polls must resample the cursor even without window events');
for (const cursor of [{ x: -1920, y: -24 }, { x: 0, y: 0 }, { x: 3960, y: 720 }]) {
    context.workspace.cursorPos = cursor;
    vm.runInContext('publishSnapshot()', context);
    assert.deepEqual(snapshot.cursor, cursor, 'snapshots must carry the latest global logical position');
    assert.equal(snapshot.requestId, undefined, 'events cannot acknowledge an old refresh');
}
context.workspace.cursorPos = { x: 10, y: NaN };
vm.runInContext('publishSnapshot()', context);
assert.deepEqual(snapshot, { windows: [] }, 'invalid positions must not retain old coordinates');
context.workspace.cursorPos = { x: -1280, y: 800 };
for (const w of [settings, menu, editor, overlay, pin, dialog, external, otherInstance,
                 layer, fullPath, unknown, local]) {
    windows.push(w);
    context.workspace.windowAdded.emit(w);
}
function flushSnapshot() {
    assert.ok(snapshotTimer, 'a window or workspace event must schedule a fresh snapshot');
    snapshotTimer.timeout.emit();
    snapshotTimer = undefined;
}
const info = window => snapshot.windows.find(w => w.id === window.internalId);
pollRefresh('4', { action: 'exclude-from-capture', value: true });
assert.equal(info(overlay).excludedFromCapture, true, 'the first reply must include pending exclusion changes');
assert.equal(settings.excludeFromCapture, false, 'settings must be capturable after migration');
assert.equal(editor.excludeFromCapture, false, 'the editor is an ordinary capturable window');
assert.equal(menu.excludeFromCapture, false, 'a tray popup must remain capturable');
assert.equal(overlay.excludeFromCapture, true, 'the selection overlay must remain excluded');
assert.equal(pin.excludeFromCapture, true, 'pinned images must retain their exclusion policy');
assert.equal(external.excludeFromCapture, false, 'another application must not be changed');
assert.equal(otherInstance.excludeFromCapture, false, 'another process with the same app ID must be left alone');
assert.equal(layer.excludeFromCapture, true, 'a local layer surface may have no desktop file name');
assert.equal(fullPath.excludeFromCapture, true, 'allow full desktop paths when PID is unavailable');
assert.equal(unknown.excludeFromCapture, false, 'a matching prefix alone must not affect foreign windows');
const beforeFlush = published;
flushSnapshot();
assert.equal(published, beforeFlush, 'a pending debounce timer should not duplicate a forced reply');
assert.deepEqual(snapshot.cursor, context.workspace.cursorPos, 'positions accompany ordinary window updates');
assert.equal(info(dialog).normal, true, 'dialogs must be selectable');
assert.equal(info(menu).normal, true, 'menus must be selectable');
assert.equal(info(otherInstance).captureOverlay, false);
assert.equal(info(local).visible, true, 'compare virtual desktops by persistent ID');
function checkVisibility(signal, expected) {
    signal.emit();
    flushSnapshot();
    assert.equal(info(local).visible, expected);
    assert.equal(info(settings).visible, true, 'empty desktop and activity lists mean all');
}
const ws = context.workspace;
local.hidden = true;
checkVisibility(local.hiddenChanged, false);
local.hidden = false;
checkVisibility(local.hiddenChanged, true);
local.minimized = true;
checkVisibility(local.minimizedChanged, false);
local.minimized = false;
checkVisibility(local.minimizedChanged, true);
ws.currentDesktop = desk2;
checkVisibility(ws.currentDesktopChanged, false);
local.desktops = [desk1, desk2];
checkVisibility(local.desktopsChanged, true);
ws.currentActivity = 'home';
checkVisibility(ws.currentActivityChanged, false);
local.activities = ['home'];
checkVisibility(local.activitiesChanged, true);
local.desktops = [desk2];
local.output = { desktop: desk1 };
checkVisibility(local.outputChanged, false);
local.output.desktop = desk2;
checkVisibility(ws.currentDesktopChanged, true);
const added = makeWindow('pinpix', { normalWindow: false, onScreenDisplay: true });
windows.push(added);
ws.windowAdded.emit(added);
assert.equal(added.excludeFromCapture, true, 'new overlays must also be excluded');
const renamed = makeWindow('pinpix');
windows.push(renamed);
ws.windowAdded.emit(renamed);
assert.equal(renamed.excludeFromCapture, false);
renamed.caption = 'pinpix-toast';
renamed.captionChanged.emit();
assert.equal(renamed.excludeFromCapture, true, 'late auxiliary titles must update exclusion');
renamed.caption = 'PinPix 设置';
renamed.captionChanged.emit();
assert.equal(renamed.excludeFromCapture, false, 'ordinary windows must not keep stale flags');
vm.runInContext('handleCommand(JSON.stringify({action:"exclude-from-capture",value:false}))', context);
assert.equal(overlay.excludeFromCapture, false, 'diagnostic disabling of exclusion must work');
flushSnapshot();
assert.equal(info(overlay).excludedFromCapture, false, 'standalone exclusion still schedules a snapshot');
console.log('KWin startup, refresh, cursor, exclusion, selection and workspace visibility checks passed');
