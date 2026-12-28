// The MS-DOS personality on the whole stack in Node: DOSBox Staging as the image carries it (/usr/systems/dos, the group
// dos's), started by the `ossys` command (whose user is a member of every group the image's access map names). A .COM
// program written here as bytes, started from bash by its own path, writes a file in its folder (C:) with its
// arguments; a batch file shows what the confinement leaves DOSBox (MOUNT of a folder outside its reach, a write into
// /home/!Boot); a 32-bit Windows program is refused, saying so; someone outside the group (the same image with no access
// map beside it) is told whose the personality is; and with the personality turned off, the file is refused. Disc
// images, configurations and a read-only folder's saves are opened as the front end's table says. And sound: a program
// sounding the PC speaker, then a note through the MPU-401 (FluidSynth), heard at its pitch by a stand-in for the page's
// audio. Skipped without an image built with the component (pnpm ports dosbox-staging, then OSSYS_RISCOS_MODULES=1 pnpm image).
import { execFile } from "node:child_process";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterAll, beforeAll, describe, expect, it } from "vitest";
import { bootStack, FakeAudio, out, root, shutDown, type Stack } from "@ossys/test-kit";
import { conf, cputest, paged, pm16, pm32, sections, sieve, smc, step } from "./workloads.ts";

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

// A CD image of one empty directory (ISO 9660: the volume descriptor at sector 16, its terminator, the path tables and
// the root directory), enough for DOS to mount as a CD.
function iso9660(): Buffer {
  const S = 2048, b = Buffer.alloc(21 * S);
  const both32 = (at: number, v: number) => { b.writeUInt32LE(v, at); b.writeUInt32BE(v, at + 4); };
  const both16 = (at: number, v: number) => { b.writeUInt16LE(v, at); b.writeUInt16BE(v, at + 2); };
  const record = (at: number, name: number) => {
    b[at] = 34; both32(at + 2, 20); both32(at + 10, S); b[at + 25] = 2; both16(at + 28, 1); b[at + 32] = 1; b[at + 33] = name;
  };
  const pvd = 16 * S;
  b[pvd] = 1; b.write("CD001", pvd + 1, "latin1"); b[pvd + 6] = 1;
  b.write("OSSYS".padEnd(32), pvd + 40, "latin1");
  both32(pvd + 80, 21); both16(pvd + 120, 1); both16(pvd + 124, 1); both16(pvd + 128, S); both32(pvd + 132, 10);
  b.writeUInt32LE(18, pvd + 140); b.writeUInt32BE(19, pvd + 148);
  record(pvd + 156, 0);
  b[pvd + 881] = 1;
  b[17 * S] = 255; b.write("CD001", 17 * S + 1, "latin1"); b[17 * S + 6] = 1;
  b[18 * S] = 1; b.writeUInt32LE(20, 18 * S + 2); b.writeUInt16LE(1, 18 * S + 6);
  b[19 * S] = 1; b.writeUInt32BE(20, 19 * S + 2); b.writeUInt16BE(1, 19 * S + 6);
  record(20 * S, 0); record(20 * S + 34, 1);
  return b;
}

describe.skipIf(!inImage)("MS-DOS programs, started by DOSBox Staging from the image", () => {
  let dir = "";
  const run = (args: string[], img?: string): Promise<{ code: number; text: string }> =>
    new Promise((done) => {
      // (As a user who chose to confine MS-DOS programs, Configure ▸ System (the base's ADR 0138): these tests are of what
      // confinement leaves DOSBox. Unconfined, /home/!Boot may be written, so nothing goes to ~/DOS/Saves, and MOUNT reaches any folder.)
      execFile("node", [main, "run", "--no-cache", ...(img ? ["--image", img] : []), "--option", "personalities.confined=dos", "--mount", `${dir}:/tmp/d`,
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

  // Files and images (stage 5a): each kind of file opened starts the drives it should. The machine folder's
  // dosbox.conf, whose [autoexec] comes after the front end's mounts, writes Staging's list of them into a folder of
  // the test's and ends; the images are made by Staging's own MAKEIMG (from a configuration opened so, itself a case), and a
  // CD's by the test (iso9660 below).
  it("opens images and configurations with the drives they need", async () => {
    writeFileSync(join(dir, "DISC.ISO"), iso9660());
    writeFileSync(join(dir, "machine.conf"), ["[autoexec]", "@MOUNT O /tmp/d/out >NUL", "@MOUNT > O:\\MOUNTS.TXT", "@EXIT", ""].join("\r\n"));
    // (Its own drives/e, so that its mounts are told from the machine folder's.)
    mkdirSync(join(dir, "!GAME", "drives", "e"), { recursive: true });
    writeFileSync(join(dir, "!GAME", "dosbox.conf"), "[cpu]\n");
    mkdirSync(join(dir, "out"), { recursive: true });
    // (MAKEIMG asks before it writes: answered from a file.)
    mkdirSync(join(dir, "mk"), { recursive: true });
    writeFileSync(join(dir, "mk", "dosbox.conf"), ["[autoexec]", "@MOUNT O /tmp/d/out >NUL", "@ECHO Y> O:\\Y.TXT",
      "@MAKEIMG /tmp/d/FLOP.IMA -t fd_1440kb < O:\\Y.TXT >NUL", "@MAKEIMG /tmp/d/HD.IMG -t hd_20mb < O:\\Y.TXT >NUL", "@EXIT", ""].join("\r\n"));
    const open = (file: string, as: string) => `/usr/systems/dos/bin/dosbox --ossys-open '${file}' >/dev/null 2>&1; mv /tmp/d/out/MOUNTS.TXT /tmp/d/out/${as}.TXT`;
    const script = [
      "set -e; /usr/systems/dos/bin/dosbox --ossys-open /tmp/d/mk/dosbox.conf",
      "mkdir -p ~/DOS/drives/c && cp /tmp/d/machine.conf ~/DOS/dosbox.conf",
      open("/tmp/d/FLOP.IMA", "FLOPPY"), open("/tmp/d/HD.IMG", "HDD"), open("/tmp/d/DISC.ISO", "CD"), open("/tmp/d/!GAME", "CONF"), "echo done",
    ].join("\n");
    expect(await run(["/bin/bash", "-c", script])).toEqual({ code: 0, text: "done\n" });
    // (MOUNT's table, without its colours: "A:   FAT image   /tmp/d/FLOP.IMA".)
    const mounts = (as: string) => readFileSync(join(dir, "out", `${as}.TXT`), "latin1").replace(new RegExp(`${String.fromCharCode(27)}\\[[0-9;]*m`, "g"), "");
    expect(mounts("FLOPPY"), mounts("FLOPPY")).toMatch(/^ A: +FAT image .*FLOP\.IMA/m);
    expect(mounts("FLOPPY"), mounts("FLOPPY")).toMatch(/^ C: +Local directory +drives\/c\//m);
    expect(mounts("HDD"), mounts("HDD")).toMatch(/^ C: +FAT image .*HD\.IMG/m);
    expect(mounts("CD"), mounts("CD")).toMatch(/^ D: .*DISC\.ISO/m);
    expect(mounts("CONF"), mounts("CONF")).toMatch(/^ E: +Local directory +drives\/e\//m);
  }, 180_000);

  it("keeps what a program writes in a folder DOS may not write to in ~/DOS/Saves", async () => {
    const script = "mkdir -p '/home/!Boot/ROGAME' && cp /tmp/d/HELLO.COM '/home/!Boot/ROGAME/' && '/home/!Boot/ROGAME/HELLO.COM' kept"
      + " && cat ~/DOS/Saves/ROGAME/HELLO.TXT && ls '/home/!Boot/ROGAME'";
    expect(await run(["/bin/bash", "-c", script])).toEqual({ code: 0, text: "hello from DOS: keptHELLO.COM\n" });
  }, 180_000);

  // The dynamic core (DOSBox's recompiler with OSSys's WebAssembly back end, `core = auto`) against the interpreting
  // one (`core = normal`): programs of our own (workloads.ts), each leaving words made of its results. They must agree,
  // word for word; and the dynamic core must have compiled blocks in each, or the check would be of nothing.
  it("gives with the dynamic core what the interpreting core gives: instructions and their flags, protected mode in 16 and 32 bits, paging, faults, the trap flag, code that changes itself", async () => {
    const programs = { CPUTEST: cputest(), PM32: pm32(), PAGED: paged(), PM16: pm16(), STEP: step(), SMC: smc(), SIEVE: sieve(2) };
    const names = Object.keys(programs) as (keyof typeof programs)[];
    for (const core of ["normal", "auto"] as const) {
      mkdirSync(join(dir, core));
      writeFileSync(join(dir, core, "dosbox.conf"), conf(core));
      for (const n of names) writeFileSync(join(dir, core, `${n}.COM`), programs[n], { mode: 0o755 });
    }
    const script = `for c in normal auto; do cd /tmp/d/$c; for p in ${names.join(" ")}; do DOSBOX_JIT_STATS=1 ./$p.COM 2>> stats.txt; mv R.BIN $p.BIN; done; done; echo done`;
    expect(await run(["/bin/bash", "-c", script])).toEqual({ code: 0, text: "done\n" });
    const result = (core: string, n: string) => readFileSync(join(dir, core, `${n}.BIN`));
    const words = (b: Buffer) => sections.map((_, i) => b.readUInt16LE(2 * i));
    const normal = words(result("normal", "CPUTEST")), auto = words(result("auto", "CPUTEST"));
    expect(sections.filter((_, i) => normal[i] !== auto[i])).toEqual([]);
    // (Not every section the same word, which a test that ran nothing would give.)
    expect(new Set(normal).size).toBeGreaterThan(sections.length / 2);
    for (const n of ["PM32", "PAGED", "PM16", "STEP", "SMC"]) expect(result("auto", n).toString("hex"), n).toBe(result("normal", n).toString("hex"));
    expect(result("normal", "PAGED").readUInt32LE(8)).toBe(20); // the page faults
    expect(result("normal", "PM16").readUInt16LE(4)).toBe(3000); // the faults past the tables' limits
    for (const core of ["normal", "auto"]) expect(result(core, "SIEVE").readUInt16LE(4), core).toBe(1899); // the primes
    const compiled = [...readFileSync(join(dir, "auto", "stats.txt"), "latin1").matchAll(/(\d+) compiled/g)].map((m) => Number(m[1]));
    expect(compiled.length).toBe(names.length);
    // (STEP is stepped throughout, which is the normal core's work: nothing of it is compiled.)
    expect(names.filter((_, i) => !compiled[i])).toEqual(["STEP"]);
    expect(readFileSync(join(dir, "normal", "stats.txt"), "latin1")).not.toMatch(/[1-9]\d* compiled/);
  }, 180_000);

  it("is not there for someone outside the group dos", async () => {
    expect(await run(["/tmp/d/HELLO.COM"], join(dir, "img"))).toEqual({ code: 126, text: "/tmp/d/HELLO.COM: MS-DOS programs are for members of the group dos\n" });
  }, 180_000);
});

// TONE.COM: the PC speaker at 440 Hz for a second (the timer's channel 2, divisor 2712, gated by port 61h), a second's
// silence, then a flute's A (General MIDI 73, note 69) for a second through the MPU-401 in UART mode, which Staging plays
// by FluidSynth with the system's soundfont. (INT 15h, AH=86h, waits CX:DX microseconds.)
const wait = (us: number) => [0xb9, us >>> 16, 0x00, 0xba, us & 0xff, (us >>> 8) & 0xff, 0xb4, 0x86, 0xcd, 0x15];
const TONE = Buffer.from([
  0xb0, 0xb6, 0xe6, 0x43, 0xb8, 0x98, 0x0a, 0xe6, 0x42, 0x88, 0xe0, 0xe6, 0x42, // channel 2, square wave, 2712
  0xe4, 0x61, 0x0c, 0x03, 0xe6, 0x61, ...wait(1_000_000), 0xe4, 0x61, 0x24, 0xfc, 0xe6, 0x61, ...wait(1_000_000), // on, off
  0xba, 0x31, 0x03, 0xb0, 0x3f, 0xee, 0x4a, // UART mode; data port 330h
  ...[0xc0, 73, 0x90, 69, 100].flatMap((b) => [0xb0, b, 0xee]), ...wait(1_000_000), // flute; note on
  ...[0x80, 69, 0].flatMap((b) => [0xb0, b, 0xee]), ...wait(500_000), 0xb8, 0x00, 0x4c, 0xcd, 0x21, // note off; exit
]);

/** The strongest frequency from 200 to 1000 Hz of a mono signal, by a discrete Fourier transform at each whole hertz. */
function pitch(x: number[], rate: number): number {
  let best = 0, at = 0;
  for (let f = 200; f <= 1000; f++) {
    let re = 0, im = 0;
    for (let i = 0; i < x.length; i++) { const a = (2 * Math.PI * f * i) / rate; re += x[i]! * Math.cos(a); im += x[i]! * Math.sin(a); }
    if (re * re + im * im > best) { best = re * re + im * im; at = f; }
  }
  return at;
}

describe.skipIf(!existsSync(staged) || !existsSync(new URL("usr/share/soundfonts/default.sf2", out)))("MS-DOS sound", () => {
  const audio = new FakeAudio("running");
  let s: Stack | undefined;
  let dir = "";
  beforeAll(async () => {
    dir = mkdtempSync(join(tmpdir(), "dos-sound-"));
    writeFileSync(join(dir, "TONE.COM"), TONE);
    // (No desktop here: SDL's video is its dummy; its sound is its OSS driver on /dev/dsp.)
    writeFileSync(join(dir, "tone.sh"), "SDL_VIDEODRIVER=dummy /home/TONE.COM\n");
    const sys = new URL(".cache/ports/systems/dos/", root);
    s = await bootStack({
      "usr/lib/personalities/dos.json": manifest, "bin/bash": bash, "bin/sh": new URL("sh", bash),
      "usr/systems/dos/bin/dosbox": new URL("bin/dosbox", sys), "usr/systems/dos/dosbox-ossys.conf": new URL("dosbox-ossys.conf", sys),
      "usr/share/soundfonts/default.sf2": new URL("usr/share/soundfonts/default.sf2", out), "home/TONE.COM": new URL(`file://${join(dir, "TONE.COM")}`),
      "home/tone.sh": new URL(`file://${join(dir, "tone.sh")}`),
    }, {}, { audio });
  }, 120_000);
  afterAll(async () => {
    audio.stop();
    if (s) await shutDown(s);
    if (dir) rmSync(dir, { recursive: true, force: true });
  });

  it("plays the PC speaker and General MIDI through FluidSynth on the audio device, each at its pitch", async () => {
    audio.run(1);
    await s!.run("/bin/bash /home/tone.sh", 120_000);
    audio.stop();
    // (The stream DOSBox played on, by SDL's OSS driver: 48 kHz stereo. Its loud stretches, in tenths of a second.)
    const g = [...audio.gone, ...audio.streams.values()].filter((x) => x.ring.rate === 48000 && x.ring.channels === 2).pop();
    expect(g, "no 48 kHz stereo stream").toBeDefined();
    const left = g!.played.filter((_, i) => i % 2 === 0);
    const runs: [number, number][] = [];
    for (let t = 0; t + 4800 <= left.length; t += 4800) {
      const loud = Math.sqrt(left.slice(t, t + 4800).reduce((a, v) => a + v * v, 0) / 4800) > 0.005;
      const last = runs[runs.length - 1];
      if (loud && last && last[1] === t) last[1] = t + 4800;
      else if (loud) runs.push([t, t + 4800]);
    }
    const long = runs.filter(([a, b]) => b - a >= 4800 * 5);
    expect(long.length, JSON.stringify(runs)).toBe(2);
    // (A tenth of a second from the middle of each.)
    const middle = ([a, b]: [number, number]) => left.slice(Math.floor((a + b) / 2) - 2400, Math.floor((a + b) / 2) + 2400);
    expect(Math.abs(pitch(middle(long[0]!), 48000) - 440), "the speaker's pitch").toBeLessThanOrEqual(5);
    expect(Math.abs(pitch(middle(long[1]!), 48000) - 440), "the flute's pitch").toBeLessThanOrEqual(5);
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
