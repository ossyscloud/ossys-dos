// The MS-DOS personality on the whole stack in Node: DOSBox Staging as the image carries it (/usr/systems/dos, the group
// dos's), started by the `ossys` command (whose user is a member of every group the image's access map names). A .COM
// program written here as bytes, started from bash by its own path, writes a file in its folder (C:) with its
// arguments; a batch file shows what the confinement leaves DOSBox (MOUNT of a folder outside its reach, a write into
// /home/!Boot); a 32-bit Windows program is refused, saying so; someone outside the group (the same image with no access
// map beside it) is told whose the personality is; and with the personality turned off, the file is refused. Skipped
// without an image built with the component (pnpm ports dosbox-staging, then OSSYS_RISCOS_MODULES=1 pnpm image).
import { execFile } from "node:child_process";
import { existsSync, mkdtempSync, readFileSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterAll, beforeAll, describe, expect, it } from "vitest";
import { bootStack, out, root, shutDown, type Stack } from "@ossys/test-kit";

const staged = new URL(".cache/ports/systems/dos/bin/dosbox", root).pathname;
const image = new URL(".cache/img/", root).pathname;
const access = new URL(".cache/img-access.json", root).pathname;
const main = new URL("packages/cli/src/main.ts", root).pathname;
const manifest = new URL("../ports/dosbox-staging/personality.json", import.meta.url);
const bash = new URL("bin/bash", out);
const inImage = existsSync(staged) && existsSync(access) && readFileSync(access, "utf8").includes('"dos"');

// HELLO.COM: creates HELLO.TXT in the current directory and writes "hello from DOS:" and its command tail (the
// arguments, after a space) into it, then exits. (int 21h: 3Ch create, 40h write, 3Eh close, 4Ch exit.)
const HELLO = Buffer.concat([
  Buffer.from([
    0xb4, 0x3c, 0x31, 0xc9, 0xba, 0x2d, 0x01, 0xcd, 0x21, 0x72, 0x1d, // create HELLO.TXT (jc to exit)
    0x89, 0xc3, 0xb4, 0x40, 0xb9, 0x0f, 0x00, 0xba, 0x37, 0x01, 0xcd, 0x21, // write the message
    0xb4, 0x40, 0x8a, 0x0e, 0x80, 0x00, 0x30, 0xed, 0xba, 0x81, 0x00, 0xcd, 0x21, // write the command tail
    0xb4, 0x3e, 0xcd, 0x21, 0xb8, 0x00, 0x4c, 0xcd, 0x21, // close; exit
  ]),
  Buffer.from("HELLO.TXT\0hello from DOS:", "latin1"),
]);
// What DOSBox may reach, as a batch file: a folder outside the personality's reach mounted (DOSBox says the folder is
// not there), and a file written into /home/!Boot (read-only for every confined personality).
const REACH = ["@ECHO OFF", "MOUNT X /etc > C:\\MOUNT.TXT", 'MOUNT B "/home/!Boot" > NUL', "IF EXIST B:\\SEEN.TXT ECHO boot seen> C:\\BOOT.TXT",
  "ECHO x > B:\\T.TXT", "IF EXIST B:\\T.TXT ECHO boot written>> C:\\BOOT.TXT", "IF NOT EXIST B:\\T.TXT ECHO boot kept>> C:\\BOOT.TXT", ""].join("\r\n");
// A 32-bit Windows program's headers: MZ, the relocation table at 0x40 (so a new header is there), PE at 0x40.
const PE = Buffer.alloc(0x60);
PE.write("MZ", 0, "latin1");
PE.writeUInt16LE(0x40, 0x18);
PE.writeUInt32LE(0x40, 0x3c);
PE.write("PE\0\0", 0x40, "latin1");

describe.skipIf(!inImage)("MS-DOS programs, started by DOSBox Staging from the image", () => {
  let dir = "";
  const run = (args: string[], img?: string): Promise<{ code: number; text: string }> =>
    new Promise((done) => {
      execFile("node", [main, "run", "--no-cache", ...(img ? ["--image", img] : []), "--mount", `${dir}:/tmp/d`,
        "--env", "SDL_VIDEODRIVER=dummy", "--env", "SDL_AUDIODRIVER=dummy", ...args], { timeout: 180_000 }, (e, stdout, stderr) =>
        done({ code: e ? (typeof e.code === "number" ? e.code : -1) : 0, text: stdout + stderr }));
    });

  beforeAll(() => {
    dir = mkdtempSync(join(tmpdir(), "dos-"));
    writeFileSync(join(dir, "HELLO.COM"), HELLO, { mode: 0o755 });
    writeFileSync(join(dir, "REACH.BAT"), REACH, { mode: 0o755 });
    writeFileSync(join(dir, "WIN.EXE"), PE, { mode: 0o755 });
    // Someone outside every group: the same image, with no access map beside it.
    symlinkSync(image, join(dir, "img"));
  });
  afterAll(() => { if (dir) rmSync(dir, { recursive: true, force: true }); });

  it("runs a .COM program started from bash by its path, in its folder as C:, with its arguments, and leaves when it ends", async () => {
    expect(await run(["/bin/bash", "-c", "cd /tmp/d && ./HELLO.COM one two; echo status $?"])).toEqual({ code: 0, text: "status 0\n" });
    expect(readFileSync(join(dir, "HELLO.TXT"), "latin1")).toBe("hello from DOS: one two");
  }, 180_000);

  it("is held to its personality's reach: a folder outside it is not there, and /home/!Boot is read-only", async () => {
    expect(await run(["/bin/bash", "-c", "mkdir -p '/home/!Boot' && echo x > '/home/!Boot/SEEN.TXT' && /tmp/d/REACH.BAT"])).toEqual({ code: 0, text: "" });
    const mount = readFileSync(join(dir, "MOUNT.TXT"), "latin1");
    expect(mount, mount).toMatch(/not exist|doesn't exist|not found/i);
    expect(readFileSync(join(dir, "BOOT.TXT"), "latin1")).toBe("boot seen\r\nboot kept\r\n");
  }, 180_000);

  it("refuses a Windows program, saying so", async () => {
    expect(await run(["/tmp/d/WIN.EXE"])).toEqual({ code: 126, text: "/tmp/d/WIN.EXE: a 32-bit Windows program: MS-DOS programs only run here\n" });
  }, 180_000);

  it("is not there for someone outside the group dos", async () => {
    expect(await run(["/tmp/d/HELLO.COM"], join(dir, "img"))).toEqual({ code: 126, text: "/tmp/d/HELLO.COM: MS-DOS programs are for members of the group dos\n" });
  }, 180_000);
});

describe.skipIf(!existsSync(bash))("the MS-DOS personality turned off", () => {
  let s: Stack | undefined;
  let dir = "";
  beforeAll(async () => {
    dir = mkdtempSync(join(tmpdir(), "dos-off-"));
    writeFileSync(join(dir, "HELLO.COM"), HELLO);
    // (Only its manifest: turned off, what the table starts is /bin/sh saying so, and DOSBox is never started.)
    s = await bootStack({ "usr/lib/personalities/dos.json": manifest, "bin/bash": bash, "bin/sh": new URL("sh", bash), "home/HELLO.COM": new URL(`file://${join(dir, "HELLO.COM")}`) });
  }, 60_000);
  afterAll(async () => {
    if (s) await shutDown(s);
    if (dir) rmSync(dir, { recursive: true, force: true });
  });

  it("refuses a DOS program, saying where it is turned on", async () => {
    s!.host.display.options = [["personalities.off", "dos"]];
    try {
      expect(await s!.run("/bin/bash -c /home/HELLO.COM", 30_000)).toBe("/home/HELLO.COM: MS-DOS programs are turned off (Configure ▸ System ▸ Personalities)\nReturn code 126\n");
    } finally { s!.host.display.options = []; }
  }, 60_000);
});
