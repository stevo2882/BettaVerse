// Phone -> store -> restart -> touchscreen, end to end: readings and a feeding logged on the
// phone page, the simulator stopped, then the Home screen rendered from the same data folder
// 2.5 hours later and compared with goldens/phone_to_screen.png, pixel for pixel.
// After an intended change: UPDATE_GOLDENS=1 npx playwright test journeys/screen.spec.js
const { test, expect, NOW } = require('../fixtures');
const { spawnSync } = require('child_process');
const fs = require('fs');
const path = require('path');

const SIM = process.env.AQUARIUM_SIM || path.resolve(__dirname, '../../simulator/build/aquarium_sim');
const GOLDEN = path.resolve(__dirname, '../goldens/phone_to_screen.png');

test('what the phone saves is what the screen shows after a restart', async ({ page, sim }, testInfo) => {
  test.skip(testInfo.project.name !== 'android', 'the screen does not depend on the browser');
  await page.goto('/');
  const save = async (label, value) => {
    await page.locator('#metric').selectOption({ label });
    await page.locator('#value').fill(String(value));
    await page.locator('#rform').getByRole('button', { name: 'Save' }).click();
    await expect(page.locator('#rhint')).toHaveText('Saved');
  };
  await save('pH', 7.8);
  await save('Ammonia', 0.25);
  await save('Temperature', 78.5);
  await page.locator('#ctype').selectOption('feeding');
  await page.locator('#cform').getByRole('button', { name: 'Save' }).click();
  await expect(page.locator('#chint')).toHaveText('Saved');
  await sim.stop({ keepData: true });

  const shot = testInfo.outputPath('phone_to_screen.png');
  const update = !!process.env.UPDATE_GOLDENS;
  const r = spawnSync(SIM, [], {
    env: {
      ...process.env,
      SDL_VIDEODRIVER: 'dummy',
      AQUARIUM_DATA: path.join(sim.dir, 'data'),
      AQUARIUM_NOW: String(NOW + 9000),   // 2.5 h later: every age reads "2 h", whatever the seconds
      AQUARIUM_BOOT_ID: '8',
      AQUARIUM_SCREENSHOT: shot,
      ...(update ? {} : { AQUARIUM_GOLDEN: GOLDEN }),
    },
    encoding: 'utf8',
    timeout: 20000,
  });
  if (fs.existsSync(shot)) await testInfo.attach('screen', { path: shot, contentType: 'image/png' });
  const diff = shot.replace(/\.png$/, '-diff.png');
  if (fs.existsSync(diff)) await testInfo.attach('changed pixels (red)', { path: diff, contentType: 'image/png' });
  const log = `${r.stdout}${r.stderr}`;
  if (update) {
    expect(r.status, log).toBe(0);
    fs.copyFileSync(shot, GOLDEN);
    return;
  }
  expect(r.status, `${log}\n(exit 3: frame changed, 4: no golden; UPDATE_GOLDENS=1 rewrites it)`).toBe(0);
});
