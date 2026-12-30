// Drives the test-harness client (HoT/Game/TestHarness.cpp). Every command checks the client is alive and answering, and
// stops with the reason when it is not, instead of waiting out a timeout.
//
// deno run -A hc.ts start                  start the client (bin/Harness, HOT_HARNESS_DIR=bin/Harness/io), wait until it answers
// deno run -A hc.ts login [seconds]        log in and enter the world; reports each step and why it failed
// deno run -A hc.ts run <file.lua> [s]     run a job (it may schedule steps with HarnessAfter/Until/Screenshot) and print its output
// deno run -A hc.ts -e "<lua>" [s]         the same for a snippet
// deno run -A hc.ts status                 the client's status and how fresh it is
// deno run -A hc.ts stop                   close the harness client (only the one this tool started)
//
// Job helpers (Lua, inside the client): HarnessAfter(ms, fn), HarnessUntil(cond, ms, fn(ok)), HarnessScreenshot(fn(path)),
// HarnessCamera(x, y, z, tx, ty, tz[, roll]) / HarnessCamera(), HarnessHidePlayer(bool), HarnessTimeout(ms), HarnessTime(),
// HarnessLoginState(), HarnessWrite(...). Tools/Harness/lib.lua has helpers built on these (GM commands, shots round a point).
const ROOT = new URL("../../", import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, "$1");
// Several clients can run side by side, each from its own folder in bin: HARNESS=HarnessB hc.ts ...
const BIN = `${ROOT}bin/${Deno.env.get("HARNESS") ?? "Harness"}`;
const IO = `${BIN}/io`;
const EXE = `${BIN}/WowClient64.exe`;
const LIB = `${ROOT}Tools/Harness/lib.lua`;
const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

function readStatus(): Record<string, string> | null {
  try {
    const out: Record<string, string> = {};
    for (const line of Deno.readTextFileSync(`${IO}/status.txt`).split(/\r?\n/)) {
      const at = line.indexOf(" ");
      if (at > 0) out[line.slice(0, at)] = line.slice(at + 1);
    }
    return out;
  } catch {
    return null;
  }
}

function statusAge(s: Record<string, string> | null) {
  return s ? Math.round(Date.now() / 1000 - Number(s.time ?? 0)) : Infinity;
}

function pid(): number | null {
  try {
    return Number(Deno.readTextFileSync(`${IO}/pid`).trim()) || null;
  } catch {
    return null;
  }
}

async function alive(id: number | null) {
  if (!id) return false;
  const out = await new Deno.Command("tasklist", { args: ["/FI", `PID eq ${id}`, "/NH"], stdout: "piped" }).output();
  return new TextDecoder().decode(out.stdout).includes(String(id));
}

function tail(file: string, lines: number) {
  try {
    return Deno.readTextFileSync(file).trimEnd().split(/\r?\n/).slice(-lines).join("\n");
  } catch {
    return "(none)";
  }
}

// Why the client is not answering, from its process, crash log and connection log
async function diagnose(): Promise<string> {
  const id = pid();
  const parts = [];
  parts.push(await alive(id) ? `process ${id} is running but not answering` : `process ${id ?? "?"} is not running`);
  const crash = tail(`${BIN}/WowClient_crash.log`, 15);
  if (crash !== "(none)" && crash !== "") parts.push(`crash log:\n${crash}`);
  const dialog = tail(`${IO}/error.txt`, 15);
  if (dialog !== "(none)" && dialog !== "") parts.push(`message box text:\n${dialog}`);
  parts.push(`connection.log:\n${tail(`${BIN}/Logs/connection.log`, 4)}`);
  return parts.join("\n");
}

function fail(message: string): never {
  console.log(`FAILED: ${message}`);
  Deno.exit(1);
}

async function requireAnswering(maxAge = 3) {
  const s = readStatus();
  if (statusAge(s) > maxAge) fail(`the client's status is ${statusAge(s)} s old\n${await diagnose()}`);
  return s!;
}

// Sends a job and waits for its result, checking every second that the client is still answering
async function job(lua: string, timeoutS = 60): Promise<string> {
  await requireAnswering();
  const full = `HarnessTimeout(${Math.round(timeoutS * 1000)})\n${lua}`;
  try { Deno.removeSync(`${IO}/result.txt`); } catch { /* none */ }
  Deno.writeTextFileSync(`${IO}/cmd.lua.tmp`, full);
  Deno.renameSync(`${IO}/cmd.lua.tmp`, `${IO}/cmd.lua`);
  const start = Date.now();
  let lastCheck = start;
  while (Date.now() - start < timeoutS * 1000 + 5000) {
    try {
      return Deno.readTextFileSync(`${IO}/result.txt`).trimEnd();
    } catch { /* not yet */ }
    await sleep(30);
    if (Date.now() - lastCheck > 1000) {
      lastCheck = Date.now();
      const s = readStatus();
      if (statusAge(s) > 4) {
        try { Deno.removeSync(`${IO}/cmd.lua`); } catch { /* taken */ }
        fail(`the client stopped answering during the job\n${await diagnose()}`);
      }
    }
  }
  try { Deno.removeSync(`${IO}/cmd.lua`); } catch { /* taken */ }
  fail(`no result after ${timeoutS} s (status: ${JSON.stringify(readStatus())})`);
}

function withLib(lua: string) {
  try {
    return `${Deno.readTextFileSync(LIB)}\n${lua}`;
  } catch {
    return lua;
  }
}

async function start() {
  if (await alive(pid()) && statusAge(readStatus()) <= 3) {
    console.log(`already running (pid ${pid()})`);
    return;
  }
  try { Deno.removeSync(`${IO}/status.txt`); } catch { /* none */ }
  try { Deno.removeSync(`${IO}/cmd.lua`); } catch { /* none */ }
  try { Deno.removeSync(`${IO}/error.txt`); } catch { /* none */ }
  const ps = `$env:HOT_HARNESS_DIR='${IO}'; (Start-Process -FilePath '${EXE}' -WorkingDirectory '${BIN}' -PassThru).Id`;
  const out = await new Deno.Command("powershell", { args: ["-NoProfile", "-Command", ps], stdout: "piped" }).output();
  const id = Number(new TextDecoder().decode(out.stdout).trim());
  Deno.writeTextFileSync(`${IO}/pid`, String(id));
  console.log(`started pid ${id}`);
  const t0 = Date.now();
  while (Date.now() - t0 < 90000) {
    await sleep(250);
    if (!await alive(id)) fail(`the client exited while starting\n${await diagnose()}`);
    const s = readStatus();
    if (s && statusAge(s) <= 2) {
      console.log(`answering after ${((Date.now() - t0) / 1000).toFixed(1)} s, state ${s.state}`);
      return;
    }
  }
  fail(`no status after 90 s\n${await diagnose()}`);
}

// The glue screens, the login state and anything shown in a dialog, in one line
const GLUE = `local s, r = HarnessLoginState()
local where = (AccountLogin and AccountLogin:IsShown()) and "login" or (CharacterSelect and CharacterSelect:IsShown()) and "charselect" or "other"
local dialog = GlueDialog and GlueDialog:IsShown() and GlueDialogText:GetText() or ""
HarnessWrite(where, s, r, tostring(IsStreaming and IsStreaming()), tostring(IsStreamingBusy and IsStreamingBusy()),
  tostring(IsStreamingRestartPending and IsStreamingRestartPending()), (dialog:gsub("\\n", " ")))`;

// After entering the world: the File Integrity Warning (patch-9 and other test MPQs trip it) is switched off for this client and
// closed, and any other popup still up is named, so nothing silently sits over the screen
const POPUPS = `SetCVar("AnyBugReportsIMakeAreInvalid", "1")
if HOTBadMPQFrame and HOTBadMPQFrame:IsShown() then HOTBadMPQFrame:Hide() HarnessWrite("closed: File Integrity Warning") end
for i = 1, 4 do
  local f = _G["StaticPopup" .. i]
  if f and f:IsShown() then HarnessWrite("popup: " .. tostring(f.which) .. ": " .. (_G["StaticPopup" .. i .. "Text"]:GetText() or "")) end
end`;

async function login(timeoutS: number) {
  const t0 = Date.now();
  let last = "", loginSent = 0, enterSent = 0;
  // A refused login shows FAILED/<reason> for a few ms before DISCONNECTED replaces it: count refusals in connection.log
  const refusals = () => {
    try {
      return (Deno.readTextFileSync(`${BIN}/Logs/connection.log`).match(/LOGIN_STATE_FAILED result: LOGIN_(?!OK)\w+/g) ?? []);
    } catch {
      return [];
    }
  };
  const refusedBefore = refusals().length;
  while (Date.now() - t0 < timeoutS * 1000) {
    const refused = refusals();
    if (refused.length > refusedBefore) {
      const lr = refused[refused.length - 1].replace(/.*LOGIN_/, "");
      const hint = lr === "BADVERSION"
        ? "the server does not accept this build's commit: reconfigure build/harness with -DHOT_COMMIT_OVERRIDE=<published commit> and rebuild"
        : "see connection.log";
      fail(`login refused: ${lr}. ${hint}\n${tail(`${BIN}/Logs/connection.log`, 4)}`);
    }
    const s = await requireAnswering(5);
    if (s.state === "game" && s.position) {
      console.log(`in the world after ${((Date.now() - t0) / 1000).toFixed(1)} s: map ${s.map}, ${s.position}`);
      const popups = await job(POPUPS, 5);
      if (!popups.startsWith("(no output)")) console.log(popups.split("\n").filter((l) => !l.startsWith("--")).join("\n"));
      return;
    }
    if (s.state === "game") {
      await sleep(250);
      continue;
    }
    const [where, ls, lr, streaming, busy, restart, dialog] = (await job(GLUE, 5)).split("\n")[0].split("\t");
    const line = `${where} login=${ls}/${lr} streaming=${streaming} busy=${busy}${dialog ? ` dialog="${dialog}"` : ""}`;
    if (line !== last) {
      console.log(`${((Date.now() - t0) / 1000).toFixed(1)} s  ${line}`);
      last = line;
    }
    if (restart === "true") fail("streaming needs a client restart: hc.ts stop, then start");
    if (ls === "FAILED" && lr !== "OK" && lr !== "DISCONNECTED") {
      const hint = lr === "BADVERSION"
        ? "the server does not accept this build's commit: reconfigure build/harness with -DHOT_COMMIT_OVERRIDE=<published commit> and rebuild"
        : "see the dialog and connection.log";
      fail(`login refused: ${lr}. ${hint}\n${tail(`${BIN}/Logs/connection.log`, 4)}`);
    }
    if (where === "login" && streaming !== "true" && busy !== "true" && Date.now() - loginSent > 20000) {
      if (dialog) await job(`GlueDialog:Hide()`, 5);
      await job(`AccountLogin_Login()`, 5);
      loginSent = Date.now();
      console.log("  login sent");
    } else if (where === "login" && (streaming === "true" || busy === "true") && Date.now() - t0 > 60000) {
      fail("still streaming after 60 s at the login screen (is the dev channel patcher running?)");
    }
    if (where === "charselect" && Date.now() - enterSent > 20000) {
      await job(`EnterWorld()`, 5);
      enterSent = Date.now();
      console.log("  enter world sent");
    }
    await sleep(500);
  }
  fail(`not in the world after ${timeoutS} s (last: ${last})`);
}

const [cmd, a1, a2] = Deno.args;
if (cmd === "start") {
  await start();
} else if (cmd === "login") {
  await login(Number(a1 ?? 120));
} else if (cmd === "run") {
  console.log(await job(withLib(Deno.readTextFileSync(a1)), Number(a2 ?? 60)));
} else if (cmd === "-e") {
  console.log(await job(withLib(a1), Number(a2 ?? 60)));
} else if (cmd === "status") {
  const s = readStatus();
  console.log(s ? Object.entries(s).map(([k, v]) => `${k} ${v}`).join("\n") : "no status");
  console.log(`age ${statusAge(s)} s, pid ${pid()} ${await alive(pid()) ? "running" : "not running"}`);
} else if (cmd === "stop") {
  const id = pid();
  if (id && await alive(id)) {
    await new Deno.Command("taskkill", { args: ["/PID", String(id), "/F"] }).output();
    // Gone before returning, so a start straight after does not find it still answering
    const t0 = Date.now();
    while (await alive(id) && Date.now() - t0 < 15000) await sleep(200);
    try { Deno.removeSync(`${IO}/status.txt`); } catch { /* none */ }
    console.log(await alive(id) ? `pid ${id} would not close` : `stopped pid ${id}`);
  } else {
    console.log("not running");
  }
} else {
  console.log("usage: hc.ts start | login [s] | run <file.lua> [s] | -e <lua> [s] | status | stop");
}
