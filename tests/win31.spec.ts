// Windows 3.1 on the desktop (ADR 0126), from the owner's own installed Windows disc image, which is never in a
// repository, the image or a fixture: OSSYS_WIN31_MEDIA names it (a path on the machine running the tests, outside the
// checkout), and without it this test is skipped. The image comes in as a user's file does, by the Filer's Upload ▸
// Files... into /home (memory: it is gone with the page). !Win31's first run asks for it, and Use it where it is
// makes the machine (~/DOS/Windows/disc) and starts Windows. Program Manager is found by using it, whatever its
// colours: once the screen has settled, Alt, F, R opens its File ▸ Run..., which starts Notepad; Notepad saves
// PM.TXT into C:\WINDOWS; then Notepad and Windows are left by their File ▸ Exit, and the window closes as WIN ends.
// The file is read from the disc image afterwards by !Win31's own FAT reader. Then VBMOUSE.DRV is put in and Windows
// started again, for the pointer's check (below). Run by hand:
//
//   OSSYS_WIN31_MEDIA=/path/to/Windows.img OSSYS_FULL=1 pnpm -s test:e2e --project=chromium:ossys-dos win31.spec.ts
import { existsSync, statSync } from "node:fs";
import { basename } from "node:path";
import { expect, test } from "@playwright/test";
import { boot, item, openTerminal, sh, viewer } from "@ossys/test-kit/e2e";

const media = process.env.OSSYS_WIN31_MEDIA ?? "";

test("Windows 3.1 from the owner's disc image: Program Manager starts Notepad, which saves a file; Windows ends; the seamless pointer leaves no marks", async ({ page }) => {
  test.skip(!media || !existsSync(media), "OSSYS_WIN31_MEDIA does not name the owner's Windows disc image");
  test.setTimeout(50 * 60_000);
  const name = basename(media), size = statSync(media).size;
  await boot(page);
  const term = await openTerminal(page);
  const there = await sh(page, term, "test -x '/apps/Utilities/!Win31/!Run' && echo yes || echo no");
  test.skip(there.trim() !== "yes", "!Win31 is not in this image");
  await sh(page, term, "rm -rf ~/DOS/Windows ~/win31 && mkdir ~/win31 && echo made");
  await term.locator(".close").click();

  // The disc image, uploaded into ~/win31 as a user would.
  await page.locator('#iconbar .icon[data-icon-name="Files"]').click();
  await item(viewer(page, "/home"), "win31").dblclick();
  const folder = viewer(page, "/home/win31");
  await expect(folder).toBeVisible();
  await folder.click({ button: "right", position: { x: 60, y: 60 } });
  await page.locator('.menu > .entry[data-text="Upload"]').hover();
  const chooser = page.waitForEvent("filechooser");
  await page.locator('.menu .entry[data-text="Files..."]').click();
  await (await chooser).setFiles(media);
  // (The Filer Action window shows while the copy takes a while; the keyboard is left alone until it has gone.)
  const copying = page.locator(".window", { has: page.locator(".title", { hasText: /^Copying/ }) });
  await expect(copying).toBeVisible({ timeout: 60_000 });
  await expect(copying).toHaveCount(0, { timeout: 10 * 60_000 });
  const t2 = await openTerminal(page);
  expect(await sh(page, t2, `stat -c %s ~/win31/'${name}'`)).toBe(`${size}\n`);
  await t2.locator(".close").click();

  // !Win31's first run: the disc image, used where it is.
  await page.locator('#iconbar .icon[data-icon-name="Apps"]').click();
  await item(viewer(page, "/apps"), "Utilities").dblclick();
  await item(viewer(page, "/apps/Utilities"), "!Win31").dblclick();
  const box = page.locator('.window[data-kind="box"]');
  await expect(box).toBeVisible({ timeout: 120_000 });
  await box.locator("input").fill(`/home/win31/${name}`);
  await box.locator("button", { hasText: "Use it where it is" }).click();
  const win = page.locator('.window[data-kind="canvas"]');
  await expect(win).toHaveCount(1, { timeout: 120_000 });
  const canvas = win.locator("canvas");

  // Settled: a graphics screen, not mostly black, unchanged for 30 seconds (Program Manager waiting for the user).
  const look = () => canvas.evaluate((el) => {
    const c = el as HTMLCanvasElement;
    const d = c.getContext("2d")!.getImageData(0, 0, c.width, c.height).data;
    let sum = 0, dark = 0, n = 0;
    for (let i = 0; i < d.length; i += 4 * 97) { sum = (sum * 31 + d[i]! * 7 + d[i + 1]! * 3 + d[i + 2]!) >>> 0; n++; if (d[i]! + d[i + 1]! + d[i + 2]! < 60) dark++; }
    return { sum, dark: dark / n };
  });
  let last = -1, since = Date.now();
  await expect.poll(async () => {
    const now = await look();
    if (now.sum !== last || now.dark > 0.8) { last = now.sum; since = Date.now(); }
    return Date.now() - since > 30_000;
  }, { timeout: 15 * 60_000, intervals: [2000] }).toBe(true);
  await page.screenshot({ path: test.info().outputPath("settled.png") });

  // Program Manager's File ▸ Run..., Notepad, a file saved, Notepad and Windows left.
  await canvas.focus();
  const keys = async (...presses: string[]) => { for (const k of presses) { await page.keyboard.press(k); await page.waitForTimeout(700); } };
  const type = (text: string) => page.keyboard.type(text, { delay: 150 });
  // (Help ▸ About Program Manager says which mode Windows runs in: kept in the test's output.)
  await keys("Alt", "h", "a");
  await page.waitForTimeout(8000);
  await page.screenshot({ path: test.info().outputPath("about.png") });
  await keys("Enter");
  await page.waitForTimeout(3000);
  await keys("Alt", "f", "r");
  await page.waitForTimeout(3000);
  await type("notepad");
  await keys("Enter");
  await page.waitForTimeout(20_000);
  await page.screenshot({ path: test.info().outputPath("notepad.png") });
  await type("hello");
  await keys("Alt", "f", "a");
  await page.waitForTimeout(5000);
  await type("pm.txt");
  await keys("Enter");
  await page.waitForTimeout(8000);
  await keys("Alt", "f", "x");
  await page.waitForTimeout(8000);
  await keys("Alt", "f", "x");
  await page.waitForTimeout(5000);
  await keys("Enter");
  await expect(win).toHaveCount(0, { timeout: 5 * 60_000 });

  const t3 = await openTerminal(page);
  const read = "import runpy; d = runpy.run_path('/apps/Utilities/!Win31/!RunImage.py', run_name='t')['Disc']"
    + `('/home/win31/${name}'); print(d.file('WINDOWS/PM.TXT'))`;
  expect((await sh(page, t3, `python -c "${read}"`, 60_000)).trim()).toBe("b'hello'");
  expect((await sh(page, t3, "cat ~/DOS/Windows/disc")).trim()).toBe(`/home/win31/${name}`);

  // The pointer leaves no marks. VBMOUSE.DRV goes into the uploaded image (a copy in memory) as !Win31 --mouse puts
  // it, the machine's pointer seamless, and Windows started again: the pointer, parked, then taken up and down across
  // the screen and parked where it was, leaves the screen as it was. (Each upward move left marks while IMUL's flags
  // were wrong: patches/0006-imul-word-flags.patch.)
  const mouse = "import runpy; g = runpy.run_path('/apps/Utilities/!Win31/!RunImage.py', run_name='t'); d = g['Disc']"
    + `('/home/win31/${name}'); ok, st = g['put_mouse'](d, d.file('WINDOWS/SYSTEM.INI').decode('latin-1')); `
    + "open(g['MACHINE'] + '/dosbox.conf', 'w').write(g['conf'](True)); print(ok, st)";
  expect((await sh(page, t3, `python -c "${mouse}"`, 5 * 60_000)).trim()).toBe("True 0");
  await t3.locator(".close").click();
  await item(viewer(page, "/apps/Utilities"), "!Win31").dblclick();
  await expect(win).toHaveCount(1, { timeout: 120_000 });
  last = -1;
  since = Date.now();
  await expect.poll(async () => {
    const now = await look();
    if (now.sum !== last || now.dark > 0.8) { last = now.sum; since = Date.now(); }
    return Date.now() - since > 30_000;
  }, { timeout: 15 * 60_000, intervals: [2000] }).toBe(true);
  const area = (await canvas.boundingBox())!;
  const at = (fx: number, fy: number, steps = 1) => page.mouse.move(area.x + area.width * fx, area.y + area.height * fy, { steps });
  const pixels = (keep: boolean) => canvas.evaluate((el, keep) => {
    const c = el as HTMLCanvasElement;
    const d = c.getContext("2d")!.getImageData(0, 0, c.width, c.height).data;
    const g = globalThis as unknown as { win31Before?: Uint8ClampedArray };
    if (keep) { g.win31Before = d; return 0; }
    let n = 0;
    for (let i = 0; i < d.length; i += 4) if (d[i] !== g.win31Before![i] || d[i + 1] !== g.win31Before![i + 1] || d[i + 2] !== g.win31Before![i + 2]) n++;
    return n;
  }, keep);
  await at(0.05, 0.95, 5);
  await page.waitForTimeout(3000);
  await pixels(true);
  // (Rows down the screen, then back up: moves of a few rows at once, up and down, over whatever is there.)
  const rows = [0.15, 0.25, 0.35, 0.45, 0.55, 0.65, 0.75, 0.85];
  for (const fy of [...rows, ...[...rows].reverse()]) {
    await at(0.1, fy, 3);
    await at(0.9, fy, 20);
  }
  await at(0.05, 0.95, 5);
  await page.waitForTimeout(3000);
  await page.screenshot({ path: test.info().outputPath("pointer.png") });
  expect(await pixels(false)).toBe(0);
  await canvas.focus();
  await keys("Alt", "f", "x");
  await page.waitForTimeout(5000);
  await keys("Enter");
  await expect(win).toHaveCount(0, { timeout: 5 * 60_000 });
});
