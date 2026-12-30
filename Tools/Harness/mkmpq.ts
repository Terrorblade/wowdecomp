// Writes a patch MPQ for the harness client, to test changed client files at their real game paths before they are published.
// deno run -A --unstable-ffi mkmpq.ts <out.mpq> <gamePath>=<diskFile> ...
// Patch MPQs load in name order, so bin/Harness/Data/patch-9.MPQ beats the streamed patch-6. Delete it after the test.
const [out, ...pairs] = Deno.args;
const lib = Deno.dlopen("F:/WoW Resources/WDBXEditor/x64/StormLib.dll", {
  SFileCreateArchive: { parameters: ["buffer", "u32", "u32", "buffer"], result: "bool" },
  SFileAddFileEx: { parameters: ["pointer", "buffer", "buffer", "u32", "u32", "u32"], result: "bool" },
  SFileCloseArchive: { parameters: ["pointer"], result: "bool" },
});
// StormLib's TCHAR is wide on Windows
const wide = (s: string) => {
  const b = new Uint16Array(s.length + 1);
  for (let i = 0; i < s.length; i++) b[i] = s.charCodeAt(i);
  return new Uint8Array(b.buffer);
};
const ansi = (s: string) => new TextEncoder().encode(s + "\0");
try { Deno.removeSync(out); } catch { /* none */ }
const handle = new BigUint64Array(1);
// MPQ format 2 with a (listfile) and (attributes)
if (!lib.symbols.SFileCreateArchive(wide(out), 0x01000000 | 0x00100000 | 0x00200000, 4096, new Uint8Array(handle.buffer))) {
  throw new Error("SFileCreateArchive failed");
}
const h = Deno.UnsafePointer.create(handle[0]);
for (const pair of pairs) {
  const at = pair.indexOf("=");
  const game = pair.slice(0, at).replaceAll("/", "\\"), disk = pair.slice(at + 1).replaceAll("/", "\\");
  // MPQ_FILE_COMPRESS | MPQ_FILE_REPLACEEXISTING, zlib
  if (!lib.symbols.SFileAddFileEx(h, wide(disk), ansi(game), (0x00000200 | 0x80000000) >>> 0, 0x02, 0x02)) {
    throw new Error(`SFileAddFileEx failed: ${game}`);
  }
  console.log(`${game} <- ${disk}`);
}
lib.symbols.SFileCloseArchive(h);
console.log(`${out}: ${pairs.length} files`);
