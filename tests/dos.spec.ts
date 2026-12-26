// The MS-DOS personality on the desktop: DOSBox Staging started at a Terminal with no file opens a window of its own
// with the DOS prompt, in the machine folder (~/DOS, whose drives/c it mounts as C:), and takes what is typed into it:
// a directory made at the prompt is there in ~/DOS/drives/c. Skipped when the image has no DOSBox (pnpm ports
// dosbox-staging, then OSSYS_RISCOS_MODULES=1 pnpm image).
import { expect, test } from "@playwright/test";
import { boot, openTerminal, sh } from "@ossys/test-kit/e2e";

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
  // The prompt: light text on black, along the screen's left edge.
  const text = () => canvas.evaluate((el) => {
    const c = el as HTMLCanvasElement;
    const d = c.getContext("2d")!.getImageData(0, 0, c.width, c.height).data;
    let light = 0, dark = 0;
    for (let i = 0; i < d.length; i += 4 * 7) {
      if (d[i]! > 150 && d[i + 1]! > 150 && d[i + 2]! > 150) light++;
      else if (d[i]! < 30 && d[i + 1]! < 30 && d[i + 2]! < 30) dark++;
    }
    return light > 50 && dark > light * 10;
  });
  await expect.poll(text, { timeout: 60_000 }).toBe(true);
  // (Given the keyboard without a click: the window is larger than the test's screen, and its middle is under the icon bar.)
  await canvas.focus();
  // (DOS reads the keys, not the characters: the colon is Shift and the key beside L, as a person types it.)
  await page.keyboard.type("md c");
  await page.keyboard.press("Shift+Semicolon");
  await page.keyboard.type("\\typed");
  await page.keyboard.press("Enter");
  // (The Terminal has the keyboard again: the DOS window covers it.)
  await term.getByRole("textbox", { name: "Terminal input" }).focus();
  await expect.poll(() => sh(page, term, "ls ~/DOS/drives/c"), { timeout: 30_000 }).toMatch(/^TYPED\n/i);
});
