// A firmware update from the phone page, against the real simulator: it checks the file
// like the board, then acts out the restart (sim_api.cpp, "Firmware updates").
const { test, expect } = require('../fixtures');

// An image-shaped file. Its id is its appended SHA-256's first 8 bytes (fw_update.h): here
// the last 32 bytes count up from `digest`, so the default image's id is 1011121314151617
// (the page shows its first 8 digits).
function image({ marker = true, digest = 0x10 } = {}) {
  const b = Buffer.alloc(20000, 0x5a);
  b[0] = 0xe9;
  b[12] = 9;
  b[13] = 0;
  b[23] = 1;   // SHA-256 appended
  for (let i = 0; i < 32; i++) b[b.length - 32 + i] = digest + i;
  if (marker) b.write('AQUARIUM-HQ-FIRMWARE/1', 9000, 'latin1');
  return b;
}
const file = (buffer, name = 'aquarium_hq_screen.ino.bin') => ({ name, mimeType: 'application/octet-stream', buffer });

// The simulator keeps its build label after an update, like a board build whose stamp
// didn't change: only the image id tells the new firmware from the old.
test('regression: a good update was reported as a rollback when the build stamp didn\'t change', async ({ page }) => {
  await page.goto('/');
  await page.locator('#ufile').setInputFiles(file(image()));
  await page.locator('#uform').getByRole('button', { name: 'Update' }).click();
  await expect(page.locator('#uhint')).toHaveText('Installed. The device is restarting...');
  await expect(page.locator('#uhint')).toHaveText(
    'Updated: now running image 10111213 (build of simulator). It keeps it once it has run for a minute on Wi-Fi.',
    { timeout: 15000 });
});

test('the card shows the running image, before and after an update', async ({ page }) => {
  await page.goto('/');
  await expect(page.locator('#unow')).toHaveText(/^Running the build of simulator \(image 00000000\)\./);
  await page.locator('#ufile').setInputFiles(file(image()));
  await page.locator('#uform').getByRole('button', { name: 'Update' }).click();
  await expect(page.locator('#unow')).toHaveText(/^Running the build of simulator \(image 10111213\)\./, { timeout: 15000 });
});

test('the same file sent again: installed again, not a rollback', async ({ page }) => {
  await page.goto('/');
  for (const expected of [/^Updated: now running image 10111213/, /^Installed again: the same image \(10111213\) is running\.$/]) {
    await page.locator('#ufile').setInputFiles(file(image()));
    await page.locator('#uform').getByRole('button', { name: 'Update' }).click();
    await expect(page.locator('#uhint')).toHaveText(expected, { timeout: 15000 });
  }
});

// A board that rejoins Wi-Fi with another address: nothing answers at the old one, and a
// browser waits over a minute for each request there (here: forever).
test('regression: the page waited nearly an hour for a device that came back at another address', async ({ page }) => {
  await page.clock.install();
  await page.goto('/');
  await expect(page.locator('#unow')).toHaveText(/^Running the build/);
  await page.route('**/api/**', (route) => (route.request().method() === 'GET' ? undefined : route.fallback()));
  await page.locator('#ufile').setInputFiles(file(image()));
  await page.locator('#uform').getByRole('button', { name: 'Update' }).click();
  await expect(page.locator('#uhint')).toHaveText('Installed. The device is restarting...');
  for (let s = 0; s < 100; s++) await page.clock.runFor(1000);
  await expect(page.locator('#uhint')).toHaveText("The device doesn't answer at this address. Its address may have changed: "
    + 'Home on its screen shows it, open that one. If the screen shows no Wi-Fi, give it 10 minutes: '
    + "it goes back to the old firmware by itself if the new one can't connect.");
  await expect(page.locator('#uform').getByRole('button', { name: 'Update' })).toBeEnabled();
});

test('a refused file says why, and nothing restarts', async ({ page }) => {
  await page.goto('/');
  await page.locator('#uform').getByRole('button', { name: 'Update' }).click();
  await expect(page.locator('#uhint')).toHaveText('Pick the firmware file first');
  await page.locator('#ufile').setInputFiles(file(image({ marker: false }), 'bringup_test.ino.bin'));
  await page.locator('#uform').getByRole('button', { name: 'Update' }).click();
  await expect(page.locator('#uhint')).toHaveText('Not updated: not Aquarium HQ firmware (aquarium_hq_screen.ino.bin is needed)');
  await expect(page.locator('#uform').getByRole('button', { name: 'Update' })).toBeEnabled();
});

test.describe('with a device password', () => {
  test.use({ password: 'fishfood42' });

  test('the update asks for it, then goes ahead', async ({ page }) => {
    await page.goto('/');
    await page.locator('#ufile').setInputFiles(file(image()));
    await page.locator('#uform').getByRole('button', { name: 'Update' }).click();
    await expect(page.locator('#lcard')).toBeVisible();
    await page.locator('#lpass').fill('fishfood42');
    await page.locator('#lform').getByRole('button', { name: 'Log in' }).click();
    await expect(page.locator('#uhint')).toHaveText(/^Updated: now running image 10111213 /, { timeout: 15000 });
  });
});

test.describe('a new firmware that goes back by itself', () => {
  test.use({ simEnv: { AQUARIUM_UPDATE_ROLLBACK: '1' } });

  test('the page says so', async ({ page }) => {
    await page.goto('/');
    await page.locator('#ufile').setInputFiles(file(image()));
    await page.locator('#uform').getByRole('button', { name: 'Update' }).click();
    await expect(page.locator('#uhint')).toHaveText(
      "The device came back with the old firmware: the new one didn't start properly, so it went back by itself.",
      { timeout: 15000 });
  });
});
