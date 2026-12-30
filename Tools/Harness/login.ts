// Takes a freshly started harness client from the login screen into the world with the account saved in its Config.wtf.
// deno run -A login.ts <dir> [timeoutSeconds]
const [dir, timeoutArg] = Deno.args;
const deadline = Date.now() + Number(timeoutArg ?? 180) * 1000;
const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

async function run(lua: string, timeout = 10000): Promise<string | null> {
  try { Deno.removeSync(`${dir}/result.txt`); } catch { /* none */ }
  Deno.writeTextFileSync(`${dir}/cmd.lua.tmp`, lua);
  Deno.renameSync(`${dir}/cmd.lua.tmp`, `${dir}/cmd.lua`);
  const start = Date.now();
  while (Date.now() - start < timeout) {
    try { return Deno.readTextFileSync(`${dir}/result.txt`).trim(); } catch { /* not yet */ }
    await sleep(100);
  }
  try { Deno.removeSync(`${dir}/cmd.lua`); } catch { /* taken */ }
  return null;
}

const STATE = `HarnessWrite(
  (AccountLogin and AccountLogin:IsShown()) and "login" or (CharacterSelect and CharacterSelect:IsShown()) and "charselect" or (UnitName and UnitName("player") and "world") or "other",
  tostring(IsStreaming and IsStreaming()), tostring(IsStreamingBusy and IsStreamingBusy()), tostring(IsStreamingRestartPending and IsStreamingRestartPending()),
  GlueDialog and GlueDialog:IsShown() and GlueDialogText:GetText() or "")`;

let loginSent = false, enterSent = false;
while (Date.now() < deadline) {
  const r = await run(STATE);
  if (r) {
    const [where, streaming, busy, restart, dialog] = r.split("\t");
    if (dialog) console.log(`dialog: ${dialog}`);
    if (restart === "true") { console.log("restart required: stopping"); Deno.exit(1); }
    if (where === "world") {
      // Audits walk past live packs: stay alive and unattacked
      await sleep(2000);
      for (const cmd of [".revive", ".gm on", ".cheat god on"]) {
        await run(`SendChatMessage("${cmd}", "SAY") HarnessWrite("ok")`);
        await sleep(500);
      }
      console.log("in world, revived, GM mode on");
      Deno.exit(0);
    }
    if (where === "login" && streaming !== "true" && busy !== "true" && !loginSent) {
      await run("AccountLogin_Login() HarnessWrite('ok')");
      loginSent = true;
      console.log("login sent");
    }
    if (where === "charselect" && !enterSent) {
      await sleep(1500);
      await run("EnterWorld() HarnessWrite('ok')");
      enterSent = true;
      console.log("enter world sent");
    }
  }
  await sleep(1000);
}
console.log("timed out");
Deno.exit(1);
