// The MS-DOS personality on the desktop. DOSBox Staging started at a Terminal with no file opens a window of its own
// with the DOS prompt, in the machine folder (~/DOS, whose drives/c it mounts as C:), and takes what is typed into it.
// A batch file double-clicked in the Filer (drawn with DOS's own sprite) runs a .COM program, written here as bytes,
// that records the keys DOS is given: F12 and Ctrl-F2, which the desktop keeps from other programs, reach it (the
// window takes the desktop's keys, ADR 0125), the window switcher's Ctrl-` does not, and the DOS menu (a menu click
// with Ctrl held) sends F11 from Send keys. !DOS makes the machine folder and gives the prompt; iconised, emulation
// pauses (Staging's title says PAUSED) and goes on when it is seen again. Skipped when the image has no DOSBox (pnpm
// ports dosbox-staging, then OSSYS_RISCOS_MODULES=1 pnpm image). Files and images: a floppy's image opened by the Filer's
// Open with DOS is A:, and a folder dropped on the window the next free drive (D:).
import { expect, test, type Locator } from "@playwright/test";
import { gzipSync } from "node:zlib";
import { boot, item, openTerminal, sh, viewer } from "@ossys/test-kit/e2e";
import { conf, cputest, paged, pm16, pm32, sieve, smc, step } from "./workloads.ts";

/** Waits for DOS's prompt: light text on black, along the screen's left edge. (What is typed before it is there, past fifteen keys, is lost.) */
const prompted = (canvas: Locator): Promise<void> => expect.poll(() => canvas.evaluate((el) => {
  const c = el as HTMLCanvasElement;
  const d = c.getContext("2d")!.getImageData(0, 0, c.width, c.height).data;
  let light = 0, dark = 0;
  for (let i = 0; i < d.length; i += 4 * 7) {
    if (d[i]! > 150 && d[i + 1]! > 150 && d[i + 2]! > 150) light++;
    else if (d[i]! < 30 && d[i + 1]! < 30 && d[i + 2]! < 30) dark++;
  }
  return light > 50 && dark > light * 10;
}), { timeout: 60_000 }).toBe(true);

test("a DOS window opens with the prompt, and takes what is typed", async ({ page }) => {
  test.setTimeout(180_000);
  await boot(page);
  const term = await openTerminal(page);
  const there = await sh(page, term, "test -x /usr/systems/dos/bin/dosbox && echo yes || echo no");
  test.skip(there.trim() !== "yes", "DOSBox Staging is not in this image");
  await sh(page, term, "mkdir -p ~/DOS/drives/c && rm -rf ~/DOS/drives/c/TYPED");
  await sh(page, term, "/usr/systems/dos/bin/dosbox >/dev/null 2>&1 &");
  const win = page.locator('.window[data-kind="canvas"]').filter({ has: page.locator(".title", { hasText: "DOSBox" }) });
  await expect(win).toBeVisible({ timeout: 90_000 });
  const canvas = win.locator("canvas");
  await prompted(canvas);
  // (Given the keyboard without a click, which DOS would have as a mouse click.)
  await canvas.focus();
  // (DOS reads the keys, not the characters: the colon is Shift and the key beside L, as a person types it. Typed at a
  // person's pace: keys that come all at once, on a loaded machine, overrun the emulated keyboard's buffer.)
  await page.keyboard.type("md c", { delay: 60 });
  await page.keyboard.press("Shift+Semicolon");
  await page.keyboard.type("\\typed", { delay: 60 });
  await page.keyboard.press("Enter");
  // (The Terminal has the keyboard again: the DOS window covers it.)
  await term.getByRole("textbox", { name: "Terminal input" }).focus();
  await expect.poll(() => sh(page, term, "ls ~/DOS/drives/c"), { timeout: 30_000 }).toMatch(/^TYPED\n/i);
});

// KEYS.COM: reads keys by INT 16h (AH=10h, the enhanced keyboard's, which has F11 and F12) until Escape, and writes the
// scan code of each into KEYS.TXT in its folder.
const KEYS = "vwACtBDNFjwbdAWIJUfr87Q8Mcm6MQHNIYnDtECJ+YHpAAK6AALNIbQ+zSG4AEzNIUtFWVMuVFhUAA==";
const dosWindow = (page: import("@playwright/test").Page, title: RegExp) =>
  page.locator('.window[data-kind="canvas"]').filter({ has: page.locator(".title", { hasText: title }) });

test("a batch file from the Filer: DOS has F12 and Ctrl-F2, not the switcher's key; the DOS menu sends keys", async ({ page }) => {
  test.setTimeout(240_000);
  await boot(page);
  const term = await openTerminal(page);
  const there = await sh(page, term, "test -x /usr/systems/dos/bin/dosbox && echo yes || echo no");
  test.skip(there.trim() !== "yes", "DOSBox Staging is not in this image");
  await sh(page, term, `rm -rf /home/dos3 && mkdir /home/dos3 && echo ${KEYS} | base64 -d > /home/dos3/KEYS.COM && printf '@KEYS.COM\\r\\n' > /home/dos3/KEYS.BAT && echo made`);
  await term.locator(".close").click();
  await page.locator('#iconbar .icon[data-icon-name="Files"]').click();
  await item(viewer(page, "/home"), "dos3").dblclick();
  const folder = viewer(page, "/home/dos3");
  // DOS's own pictures for the files it runs (the manifest's desktop.extensions, its !Boot's sprites).
  await expect(item(folder, "KEYS.COM")).toHaveAttribute("data-sprite", "dos_file_com");
  await expect(item(folder, "KEYS.BAT")).toHaveAttribute("data-sprite", "dos_file_bat");
  await item(folder, "KEYS.BAT").dblclick();
  const win = dosWindow(page, /KEYS/i);
  await expect(win).toBeVisible({ timeout: 120_000 });
  const canvas = win.locator("canvas");
  await canvas.focus();
  await page.waitForTimeout(1500);
  await page.keyboard.press("F12");
  await page.keyboard.press("Control+F2");
  // The window switcher's key stays the desktop's: a quick press swaps to the window used before.
  await page.keyboard.down("Control");
  await page.keyboard.press("Backquote");
  await page.keyboard.up("Control");
  await expect(win).not.toHaveClass(/focused/);
  // (Back to the front by its title bar, which DOS does not hear.)
  await win.locator(".title").click();
  await canvas.focus();
  // The DOS menu: a menu click with Ctrl held (a plain one is DOS's right button). Send keys ▸ F11.
  const box = (await canvas.boundingBox())!;
  await page.keyboard.down("Control");
  await page.mouse.click(box.x + box.width / 2, box.y + box.height / 2, { button: "right" });
  await page.keyboard.up("Control");
  const entry = (text: string) => page.locator(`.menu div.entry[data-text="${text}"]`);
  await expect(entry("Send keys")).toBeVisible();
  await expect(entry("Pause")).toBeVisible();
  await entry("Send keys").hover();
  await entry("F11").click();
  await canvas.focus();
  await page.keyboard.press("Escape");
  // (Gone once DOSBox has ended: its title changes back first.)
  await expect(page.locator('.window[data-kind="canvas"]')).toHaveCount(0, { timeout: 60_000 });
  // (The window itself goes a moment after its picture: only the Filer's two are left.)
  await expect(page.locator(".window")).toHaveCount(2);
  const t2 = await openTerminal(page);
  expect((await sh(page, t2, "od -An -tx1 /home/dos3/KEYS.TXT")).trim()).toBe("86 5f 85");
});

test("!DOS makes the machine folder and gives the prompt; iconised, emulation pauses until the window is seen", async ({ page }) => {
  test.setTimeout(240_000);
  await boot(page);
  const term = await openTerminal(page);
  const there = await sh(page, term, "test -d /apps/Utilities/!DOS && echo yes || echo no");
  test.skip(there.trim() !== "yes", "!DOS is not in this image");
  await sh(page, term, "rm -rf ~/DOS && echo gone");
  await term.locator(".close").click();
  await page.locator('#iconbar .icon[data-icon-name="Apps"]').click();
  await item(viewer(page, "/apps"), "Utilities").dblclick();
  await item(viewer(page, "/apps/Utilities"), "!DOS").dblclick();
  const win = dosWindow(page, /DOSBox/);
  await expect(win).toBeVisible({ timeout: 120_000 });
  await expect(win.locator(".title")).not.toHaveText(/PAUSED/);
  await win.locator(".titlebar .iconise").click();
  await expect(win).toBeHidden();
  await expect(win.locator(".title")).toHaveText(/PAUSED/, { timeout: 20_000 });
  await page.locator("#windows .iconised").last().dblclick();
  await expect(win).toBeVisible();
  await expect(win.locator(".title")).not.toHaveText(/PAUSED/, { timeout: 20_000 });
  const t2 = await openTerminal(page);
  expect((await sh(page, t2, "cd ~/DOS && for d in drives/c Saves Captures ROMs SoundFonts; do test -d $d || echo no $d; done; test -f dosbox.conf && echo made")).trim()).toBe("made");
});

test("an image opened with DOS from the Filer's menu, and a folder dropped on its window, are its drives", async ({ page }) => {
  test.setTimeout(240_000);
  await boot(page);
  const term = await openTerminal(page);
  const there = await sh(page, term, "test -x /usr/systems/dos/bin/dosbox && echo yes || echo no");
  test.skip(there.trim() !== "yes", "DOSBox Staging is not in this image");
  // (A blank floppy's image, formatted: FAT12's boot sector and its two FATs, written by Python.)
  const fat12 = "import struct; b = bytearray(1474560); b[0:11] = b'\\xeb\\x3c\\x90OSSYS   '; "
    + "struct.pack_into('<HBHBHHBHHH', b, 11, 512, 1, 1, 2, 224, 2880, 0xf0, 9, 18, 2); b[510:512] = b'\\x55\\xaa'; "
    + "b[512:515] = b[5120:5123] = b'\\xf0\\xff\\xff'; open('/home/dos5/FLOP.IMG', 'wb').write(b)";
  await sh(page, term, `rm -rf ~/dos5 && mkdir -p ~/dos5/EXTRA ~/DOS/drives/c && rm -f ~/DOS/drives/c/M.TXT && python -c "${fat12}" && ls ~/dos5`, 60_000);
  await term.locator(".close").click();
  await page.locator('#iconbar .icon[data-icon-name="Files"]').click();
  await item(viewer(page, "/home"), "dos5").dblclick();
  const folder = viewer(page, "/home/dos5");
  await expect(item(folder, "FLOP.IMG")).toBeVisible();
  // File 'FLOP.IMG' ▸ Open with DOS (the manifest's desktop.open-with: .img is no one's to double-click).
  await item(folder, "FLOP.IMG").click({ button: "right" });
  await page.locator(`.menu > .entry[data-text="File 'FLOP.IMG'"]`).hover();
  await page.locator('.menu .entry[data-text="Open with DOS"]').click();
  const win = page.locator('.window[data-kind="canvas"]');
  await expect(win).toHaveCount(1, { timeout: 120_000 });
  await prompted(win.locator("canvas"));
  // The folder dropped on the window: the first free drive from D:.
  await item(folder, "EXTRA").dragTo(win.locator("canvas"), { targetPosition: { x: 40, y: 40 } });
  await page.waitForTimeout(1000);
  await win.locator(".title").click();
  await win.locator("canvas").focus();
  await page.keyboard.type("mount ", { delay: 60 });
  await page.keyboard.press("Shift+Period");
  await page.keyboard.type(" c", { delay: 60 });
  await page.keyboard.press("Shift+Semicolon");
  await page.keyboard.type("\\m.txt", { delay: 60 });
  await page.keyboard.press("Enter");
  await page.keyboard.type("exit", { delay: 60 });
  await page.keyboard.press("Enter");
  await expect(win).toHaveCount(0, { timeout: 60_000 });
  const t2 = await openTerminal(page);
  // (MOUNT's table: "A:   FAT image   ../dos5/FLOP.IMG".)
  const mounts = await sh(page, t2, "cat ~/DOS/drives/c/M.TXT");
  expect(mounts, mounts).toMatch(/^\s*A:\s+FAT image\s.*FLOP\.IMG/m);
  expect(mounts, mounts).toMatch(/^\s*D:\s+Local directory\s+\/home\/dos5\/EXTRA/m);
});

// SIEVE.COM: the sieve of Eratosthenes over 8191 flags (129,251 instructions a pass), again and again for five seconds
// by the CMOS clock, then the count of passes written, 32 bits, to R.BIN in its folder.
const SIEVE = "6JUAop8B6I8AOgafAXT3op8BHgf8vwAguf8fsAHzqjHbgL8AIAB0GonYAdgFAwCJ3gHGgf7+H3cJxoQAIAABxuvxQ4H7/h922IMGoQEBgxajAQDoQgA6Bp8BdQPps/+inwGKHqABMP/R46GhAYmHpQH+DqABdAPpmP+0PDHJurEBzSGJw7RAuRAAuqEBzSG0Ps0huABMzSEwwOZw5HHDAAUAAAAAAAAAAAAAAAAAAAAAUi5CSU4A";

test("with cycles = max a DOS program has the machine's speed, not the least", async ({ page }) => {
  test.setTimeout(240_000);
  await boot(page);
  const term = await openTerminal(page);
  const there = await sh(page, term, "test -x /usr/systems/dos/bin/dosbox && echo yes || echo no");
  test.skip(there.trim() !== "yes", "DOSBox Staging is not in this image");
  await sh(page, term, `rm -rf /home/dos7 && mkdir /home/dos7 && echo ${SIEVE} | base64 -d > /home/dos7/SIEVE.COM && chmod 755 /home/dos7/SIEVE.COM && printf '[cpu]\\ncpu_cycles = max\\ncpu_cycles_protected = max\\n' > /home/dos7/dosbox.conf && echo made`);
  // (A frame presented once waited for the screen, and Staging then lowered the cycles to its least, 200 a millisecond:
  // 8 passes in the five seconds. The floor is 4 million instructions a second, twenty times that and far under what
  // any machine gives.)
  const passes = Number((await sh(page, term, "cd /home/dos7 && ./SIEVE.COM >/dev/null 2>&1; od -An -tu4 -N4 R.BIN", 120_000)).trim());
  expect(passes).toBeGreaterThan(150);
});

// The dynamic core (`core = auto`: blocks that run often compiled to WebAssembly) against the interpreting one
// (`core = normal`), with programs of our own (workloads.ts): the same results from each, and more passes of the sieve
// in three seconds (about three times as many on a quiet machine: half as many again is asked).
test("the dynamic core gives what the interpreting core gives, sooner", async ({ page }) => {
  test.setTimeout(300_000);
  await boot(page);
  const term = await openTerminal(page);
  const there = await sh(page, term, "test -x /usr/systems/dos/bin/dosbox && echo yes || echo no");
  test.skip(there.trim() !== "yes", "DOSBox Staging is not in this image");
  const programs = { CPUTEST: cputest(), PM32: pm32(), PAGED: paged(), PM16: pm16(), STEP: step(), SMC: smc(), SIEVE: sieve(3) };
  await sh(page, term, "rm -rf /home/dos8 && mkdir -p /home/dos8/normal /home/dos8/auto && cd /home/dos8 && echo made");
  for (const [name, bytes] of Object.entries(programs)) {
    // (Typed a piece at a time: a line of many thousands of characters is slow to type and to read back.)
    for (const piece of gzipSync(bytes).toString("base64").match(/.{1,1000}/g)!) await sh(page, term, `echo ${piece} >> ${name}.b64; echo more`);
    await sh(page, term, `base64 -d ${name}.b64 | gunzip > normal/${name}.COM && chmod 755 normal/${name}.COM && cp normal/${name}.COM auto/ && echo made`);
  }
  await sh(page, term, `printf '${conf("normal").replace(/\n/g, "\\n")}' > normal/dosbox.conf && printf '${conf("auto").replace(/\n/g, "\\n")}' > auto/dosbox.conf && echo made`);
  const names = Object.keys(programs).join(" ");
  await sh(page, term, `for c in normal auto; do for p in ${names}; do (cd $c && ./$p.COM >/dev/null 2>&1; mv R.BIN $p.BIN); done; done; echo ran`, 240_000);
  // (Each DOS window took the keyboard, and the last gave it to nobody.)
  await term.getByRole("textbox", { name: "Terminal input" }).focus();
  const same = await sh(page, term, "for p in CPUTEST PM32 PAGED PM16 STEP SMC; do cmp -s normal/$p.BIN auto/$p.BIN && echo -n \"$p \"; done; echo");
  expect(same.trim()).toBe("CPUTEST PM32 PAGED PM16 STEP SMC");
  const passes = (await sh(page, term, "od -An -tu4 -N4 normal/SIEVE.BIN; od -An -tu4 -N4 auto/SIEVE.BIN")).trim().split(/\s+/).map(Number);
  expect(passes[0]).toBeGreaterThan(100);
  expect(passes[1]! / passes[0]!, `${passes.join(" and ")} passes`).toBeGreaterThan(1.5);
});

// MOUSE.COM: in mode 12h (640 by 480), then 13h (320 by 200), then 3 (text), resets the mouse driver (INT 33h) and waits
// for five presses of the left button, keeping where the driver says each was (function 5); then writes the thirty
// words to M.BIN in its folder.
const MOUSE = "vkoBv1QBrDz/dCEw5M0QMcDNM70FALgFADHbzTMJ23T1iciridCrTXXs69q0PDHJuk4BzSGJw7RAuTwAulQBzSG0Ps0huABMzSESEwP/TS5CSU4AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";

test("the DOS picture at its own size, shown 4:3 by the desktop: the mouse is where the pointer is in every mode", async ({ page }) => {
  test.setTimeout(240_000);
  await boot(page);
  const term = await openTerminal(page);
  const there = await sh(page, term, "test -x /usr/systems/dos/bin/dosbox && echo yes || echo no");
  test.skip(there.trim() !== "yes", "DOSBox Staging is not in this image");
  await sh(page, term, `rm -rf /home/dos8 && mkdir /home/dos8 && echo ${MOUSE} | base64 -d > /home/dos8/MOUSE.COM && chmod 755 /home/dos8/MOUSE.COM && echo made`);
  // (In a shell of its own, so that this one says nothing when it ends.)
  await sh(page, term, "(cd /home/dos8 && ./MOUSE.COM >/dev/null 2>&1 &); echo started");
  const win = dosWindow(page, /MOUSE/i);
  await expect(win).toBeVisible({ timeout: 120_000 });
  const canvas = win.locator("canvas");
  const shown = () => canvas.evaluate((c) => [(c as HTMLCanvasElement).width, (c as HTMLCanvasElement).height, c.clientWidth, c.clientHeight]);
  // The corners (a little way in: the adjust size icon lies over the very corner) and the middle, as parts of the picture.
  const places: [number, number][] = [[0.05, 0.05], [0.95, 0.05], [0.5, 0.5], [0.05, 0.95], [0.95, 0.95]];
  const sizes: number[][] = [];
  // (Mode 12h is 480 lines and mode 13h 400, 200 doubled; the text mode that follows is 400 too, and is given a moment.)
  for (const lines of [480, 400, 0]) {
    if (lines) await expect.poll(async () => (await shown())[1], { timeout: 60_000 }).toBe(lines);
    await page.waitForTimeout(lines ? 700 : 1500);
    sizes.push(await shown());
    const box = (await canvas.boundingBox())!;
    for (const [fx, fy] of places) {
      // (Held a moment: a press let go at once can be over before DOS's driver is told.)
      await page.mouse.move(box.x + box.width * fx, box.y + box.height * fy);
      await page.mouse.down();
      await page.waitForTimeout(80);
      await page.mouse.up();
      await page.waitForTimeout(250);
    }
  }
  await expect(page.locator('.window[data-kind="canvas"]')).toHaveCount(0, { timeout: 60_000 });
  // The canvas was the DOS picture's own size in each mode (the desktop scaled it), in a window that stayed 4:3.
  expect(sizes.map((s) => s[0]! * s[1]! < 800 * 600 && Math.abs(s[2]! / s[3]! - 4 / 3) < 0.01 && s[2]! === sizes[0]![2])).toEqual([true, true, true]);
  await term.getByRole("textbox", { name: "Terminal input" }).focus();
  const words = (await sh(page, term, "od -An -v -tu2 /home/dos8/M.BIN")).trim().split(/\s+/).map(Number);
  expect(words).toHaveLength(30);
  // The driver's own coordinates: 640 by 480 in mode 12h, 640 by 200 in mode 13h and in text (there in steps of 8).
  const off = [480, 200, 200].flatMap((h, m) => places.map(([fx, fy], i) => [Math.abs(words[(m * 5 + i) * 2]! - fx * 640), Math.abs(words[(m * 5 + i) * 2 + 1]! - fy * h)]));
  expect(off.every(([dx, dy], i) => dx! <= 8 && dy! <= (i < 10 ? 4 : 8)), JSON.stringify({ words, sizes })).toBe(true);
});
