// Sends Lua to a client started with HOT_HARNESS_DIR and prints what it wrote back.
// deno run -A harness.ts <dir> <file.lua> [timeoutSeconds]
// deno run -A harness.ts <dir> -e "<lua>" [timeoutSeconds]
// deno run -A harness.ts <dir> --status
const [dir, what, code, timeoutArg] = Deno.args;
if (!dir || !what) {
  console.error("usage: harness.ts <dir> <file.lua | -e lua | --status> [timeoutSeconds]");
  Deno.exit(2);
}

if (what === "--status") {
  try {
    const status = Deno.readTextFileSync(`${dir}/status.txt`);
    const time = Number(status.match(/^time (\d+)/m)?.[1] ?? 0);
    console.log(status.trimEnd());
    console.log(`age ${Math.round(Date.now() / 1000 - time)}s`);
  } catch {
    console.log("no status: the client is not running with this harness folder");
    Deno.exit(1);
  }
  Deno.exit(0);
}

const source = what === "-e" ? code : Deno.readTextFileSync(what);
const timeout = Number((what === "-e" ? timeoutArg : code) ?? 30) * 1000;
try {
  Deno.removeSync(`${dir}/result.txt`);
} catch { /* none yet */ }
Deno.writeTextFileSync(`${dir}/cmd.lua.tmp`, source);
Deno.renameSync(`${dir}/cmd.lua.tmp`, `${dir}/cmd.lua`);

const start = Date.now();
while (Date.now() - start < timeout) {
  try {
    console.log(Deno.readTextFileSync(`${dir}/result.txt`).trimEnd());
    Deno.exit(0);
  } catch { /* not yet */ }
  await new Promise((r) => setTimeout(r, 100));
}
console.error(`no result after ${timeout / 1000}s (is the client running and in the right Lua state?)`);
Deno.exit(1);
