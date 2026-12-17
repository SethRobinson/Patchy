// Checks the web build's leave prompt (docs/wasm.md, "Leave prompt") in a real browser:
// with an unsaved document, reload, Back and closing the tab must each raise the
// browser's beforeunload question; with nothing unsaved, a reload must not.
//
//   node scripts/wasm/leave-prompt-check.mjs <site-dir> [--port 8975] [--scale 75|100]
//                                            [--browser <chrome.exe>] [--headed] [--shots <dir>]
//
// <site-dir> is a staged site (build\package\wasm-site, the Patchy shell page) or the raw
// build\wasm-release folder (Qt's page). The script serves it with serve.mjs, starts a
// task-owned Chrome (or Edge, Brave) with a throwaway profile over the DevTools protocol,
// and drives Patchy with keys: Ctrl+N and Enter make a document, Alt+Backspace fills the
// layer (unsaved), Ctrl+Z undoes it (clean). --scale 75 (the default interface scale) runs
// Patchy in the shell page's scaled iframe; 100 runs it in the top page. Needs node 22 or
// later (global WebSocket); the emsdk node qualifies. Exit code 0 when every check passed.

import { spawn } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const args = process.argv.slice(2);
const option = (name, fallback) => {
  const index = args.indexOf(name);
  return index >= 0 && index + 1 < args.length ? args[index + 1] : fallback;
};
const flagNames = new Set(['--port', '--scale', '--browser', '--shots']);
const positional = args.filter((arg, index) => !arg.startsWith('--') && !flagNames.has(args[index - 1]));
if (positional.length !== 1) {
  console.error('usage: node leave-prompt-check.mjs <site-dir> [--port N] [--scale 75|100] [--browser exe] [--headed]');
  process.exit(2);
}
const site = resolve(positional[0]);
const port = Number(option('--port', '8975'));
const scale = Number(option('--scale', '75'));
const headed = args.includes('--headed');
// --shots <dir>: saves a PNG of the page after each step, to see what the keys did.
const shotsDir = option('--shots', '');
const page = existsSync(join(site, 'patchy.html')) ? 'patchy.html' : null;
if (!page) {
  console.error(`no patchy.html in ${site}`);
  process.exit(2);
}

const browserCandidates = [
  option('--browser', ''),
  'C:/Program Files/Google/Chrome/Application/chrome.exe',
  'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe',
  'C:/Program Files/BraveSoftware/Brave-Browser/Application/brave.exe',
  '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',
  '/usr/bin/google-chrome',
  '/usr/bin/chromium',
].filter(Boolean);
const browserPath = browserCandidates.find((candidate) => existsSync(candidate));
if (!browserPath) {
  console.error('no Chromium-based browser found; pass --browser');
  process.exit(2);
}

const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
const results = [];
const report = (name, ok, detail = '') => {
  results.push(ok);
  console.log(`[${ok ? 'PASS' : 'FAIL'}] ${name}${detail ? ': ' + detail : ''}`);
};

// ---- server and browser (both owned by this run) ----
const here = dirname(fileURLToPath(import.meta.url));
const server = spawn(process.execPath, [join(here, 'serve.mjs'), site, String(port)], { stdio: ['ignore', 'pipe', 'inherit'] });
await new Promise((ready, fail) => {
  server.stdout.on('data', (chunk) => { if (String(chunk).includes('serving')) ready(); });
  server.on('exit', (code) => fail(new Error(`serve.mjs exited with ${code}`)));
});
const profile = mkdtempSync(join(tmpdir(), 'patchy-leave-check-'));
const browser = spawn(browserPath, [
  ...(headed ? [] : ['--headless=new']),
  '--remote-debugging-port=0', `--user-data-dir=${profile}`, '--no-first-run', '--no-default-browser-check',
  '--disable-background-timer-throttling', '--disable-renderer-backgrounding', '--window-size=1400,900',
  'about:blank',
], { stdio: 'ignore' });
let finished = false;
const cleanup = async () => {
  if (finished) return;
  finished = true;
  try { browser.kill(); } catch { /* already gone */ }
  try { server.kill(); } catch { /* already gone */ }
  await sleep(1500);
  // Only the mkdtemp folder this run made (patchy-leave-check- prefix).
  if (profile.includes('patchy-leave-check-')) {
    try { rmSync(profile, { recursive: true, force: true }); } catch { /* the browser may still hold a file */ }
  }
};

let socket;
let nextId = 1;
const pending = new Map();
const listeners = [];
const send = (method, params = {}, sessionId) => new Promise((done, fail) => {
  const id = nextId++;
  pending.set(id, { done, fail });
  socket.send(JSON.stringify({ id, method, params, ...(sessionId ? { sessionId } : {}) }));
});
const waitForEvent = (predicate, timeoutMs) => new Promise((done) => {
  const entry = { predicate, done };
  listeners.push(entry);
  setTimeout(() => {
    const index = listeners.indexOf(entry);
    if (index >= 0) { listeners.splice(index, 1); done(null); }
  }, timeoutMs);
});

try {
  let devtoolsPort = null;
  for (let attempt = 0; attempt < 100 && devtoolsPort === null; ++attempt) {
    try { devtoolsPort = readFileSync(join(profile, 'DevToolsActivePort'), 'utf8').split('\n')[0].trim(); } catch { await sleep(100); }
  }
  if (!devtoolsPort) throw new Error('the browser did not open a DevTools port');
  const version = await (await fetch(`http://127.0.0.1:${devtoolsPort}/json/version`)).json();
  socket = new WebSocket(version.webSocketDebuggerUrl);
  await new Promise((open) => socket.addEventListener('open', open, { once: true }));
  socket.addEventListener('message', (event) => {
    const message = JSON.parse(event.data);
    if (message.id && pending.has(message.id)) {
      const { done, fail } = pending.get(message.id);
      pending.delete(message.id);
      if (message.error) fail(new Error(message.error.message)); else done(message.result);
      return;
    }
    for (const entry of [...listeners]) {
      if (entry.predicate(message)) { listeners.splice(listeners.indexOf(entry), 1); entry.done(message); }
    }
  });

  const { targetId } = await send('Target.createTarget', { url: 'about:blank' });
  const { sessionId } = await send('Target.attachToTarget', { targetId, flatten: true });
  const cmd = (method, params) => send(method, params, sessionId);
  const shot = async (name) => {
    if (!shotsDir) return;
    mkdirSync(shotsDir, { recursive: true });
    const { data } = await cmd('Page.captureScreenshot', { format: 'png' });
    writeFileSync(join(shotsDir, `${name}.png`), Buffer.from(data, 'base64'));
  };
  // The page's console, printed when a step fails to start.
  const consoleLines = [];
  listeners.push({ predicate: (m) => {
    if (m.method === 'Runtime.consoleAPICalled') {
      consoleLines.push(m.params.args.map((a) => a.value ?? a.description ?? '').join(' '));
    } else if (m.method === 'Runtime.exceptionThrown') {
      consoleLines.push('exception: ' + (m.params.exceptionDetails.exception?.description ?? m.params.exceptionDetails.text));
    }
    return false;
  }, done: () => {} });
  await cmd('Page.enable');
  await cmd('Runtime.enable');
  const evaluate = async (expression) => (await cmd('Runtime.evaluate', { expression, returnByValue: true })).result.value;
  const dialogOpening = (ms) => waitForEvent((m) => m.method === 'Page.javascriptDialogOpening' && m.sessionId === sessionId, ms);

  // A history entry to go Back to, on the same origin so the interface scale can be stored.
  const origin = `http://localhost:${port}`;
  await cmd('Page.navigate', { url: `${origin}/leave-check-start` });
  await sleep(500);
  await evaluate(`localStorage.setItem('qt-v0-Patchy-Patchy-preferences/guiScalePercent', '${scale}')`);
  // A stored setting makes the profile look like an upgrade; What's New would take the keys.
  await evaluate(`localStorage.setItem('qt-v0-Patchy-Patchy-updates/neverShowReleaseNotes', 'true')`);
  await cmd('Page.navigate', { url: `${origin}/${page}` });

  // Patchy is up when its screen element shows (in the scaled iframe when there is one).
  const appDocument = `(document.getElementById('scaled-app') ? document.getElementById('scaled-app').contentDocument : document)`;
  const ready = async (timeoutMs) => {
    const end = Date.now() + timeoutMs;
    while (Date.now() < end) {
      const shown = await evaluate(`(() => { try { const d = ${appDocument}; const s = d && d.getElementById('screen');
        return !!s && s.style.display === 'block' || !!(d && d.querySelector('canvas')); } catch (e) { return false; } })()`).catch(() => false);
      if (shown) return true;
      await sleep(500);
    }
    return false;
  };
  if (!(await ready(240000))) {
    await shot('0-not-started').catch(() => {});
    console.log(consoleLines.slice(-20).join('\n'));
    throw new Error('Patchy did not start within 4 minutes');
  }
  report('Patchy started', true, (await evaluate(`!!document.getElementById('scaled-app')`)) ? 'in the scaled iframe' : 'in the top page');
  await sleep(4000);

  const viewport = await evaluate('[innerWidth, innerHeight]');
  const click = async (x, y) => {
    for (const type of ['mousePressed', 'mouseReleased']) {
      await cmd('Input.dispatchMouseEvent', { type, x, y, button: 'left', clickCount: 1 });
    }
  };
  const key = async (keyName, code, vk, modifiers = 0, text) => {
    await cmd('Input.dispatchKeyEvent', { type: text ? 'keyDown' : 'rawKeyDown', key: keyName, code, windowsVirtualKeyCode: vk, modifiers, ...(text ? { text } : {}) });
    await cmd('Input.dispatchKeyEvent', { type: 'keyUp', key: keyName, code, windowsVirtualKeyCode: vk, modifiers });
  };
  // Qt for WebAssembly takes keys through a hidden input element in its shadow DOM; a click
  // on a bare part of the window does not focus it, so the run focuses it directly.
  const focusPatchy = () => evaluate(`(() => {
    const frame = document.getElementById('scaled-app');
    if (frame) frame.contentWindow.focus();
    const host = ${appDocument}.getElementById('qt-shadow-container');
    const input = host && host.shadowRoot && host.shadowRoot.querySelector('input.qt-window-input-element');
    if (input) input.focus();
    return !!input;
  })()`);
  const flag = () => evaluate('window.__patchyUnsavedWork === true');
  const waitFlag = async (want, ms = 15000) => {
    const end = Date.now() + ms;
    while (Date.now() < end) { if ((await flag()) === want) return true; await sleep(250); }
    return false;
  };
  // Expects the beforeunload question from `action`, then answers Stay.
  const expectPrompt = async (name, action) => {
    const opened = dialogOpening(10000);
    action().catch(() => {});
    const event = await opened;
    const ok = event !== null && event.params.type === 'beforeunload';
    report(name, ok, event ? `dialog type ${event.params.type}` : 'no dialog');
    if (event) await cmd('Page.handleJavaScriptDialog', { accept: false });
    await sleep(1000);
  };

  // A click gives the page the user activation browsers require before they ask. Before
  // any document exists the left of the work area is empty Home Screen background.
  await click(Math.round(viewport[0] * 0.2), Math.round(viewport[1] * 0.5));
  await sleep(1000);
  if (!(await focusPatchy())) throw new Error("could not find Qt's keyboard input element");
  await key('n', 'KeyN', 78, 2);
  await sleep(3000);
  await shot('0-new-document-dialog');
  await key('Enter', 'Enter', 13, 0, '\r');
  await sleep(4000);
  await shot('1-new-document');
  report('new document is clean', await waitFlag(false, 2000));

  await key('Backspace', 'Backspace', 8, 1);
  report('Alt+Backspace fill marks it unsaved', await waitFlag(true));
  await shot('2-filled');

  await expectPrompt('reload asks while unsaved', () => cmd('Page.reload'));
  const history = await cmd('Page.getNavigationHistory');
  const previous = history.entries[history.currentIndex - 1];
  await expectPrompt('Back asks while unsaved', () => cmd('Page.navigateToHistoryEntry', { entryId: previous.id }));
  await expectPrompt('closing the tab asks while unsaved', () => cmd('Page.close'));
  report('page stayed after Stay', (await evaluate('location.pathname')) === `/${page}`);

  await focusPatchy();
  await sleep(500);
  await key('z', 'KeyZ', 90, 2);
  report('Ctrl+Z back to the saved state clears it', await waitFlag(false));
  await shot('3-undone');

  const quiet = dialogOpening(6000);
  const loaded = waitForEvent((m) => m.method === 'Page.loadEventFired' && m.sessionId === sessionId, 6000);
  cmd('Page.reload').catch(() => {});
  const [dialog, load] = await Promise.all([quiet, loaded]);
  if (dialog) await cmd('Page.handleJavaScriptDialog', { accept: true });
  report('reload with nothing unsaved does not ask', dialog === null && load !== null, dialog ? 'a dialog opened' : (load ? '' : 'no reload'));
} catch (error) {
  report('run', false, error && error.message ? error.message : String(error));
} finally {
  await cleanup();
}
const failed = results.filter((ok) => !ok).length;
console.log(`[SUMMARY] ${results.length - failed} passed, ${failed} failed`);
process.exit(failed === 0 && results.length > 0 ? 0 : 1);
