// The setup page (/setup) with some API replies stubbed.
const { test, expect } = require('../fixtures');

async function stubStatus(page, change) {
  await page.route('**/api/status', async (route) => {
    const r = await route.fetch();
    const s = await r.json();
    change(s);
    await route.fulfill({ response: r, json: s });
  });
}

test('without Wi-Fi setup on this device, Save is disabled and says why', async ({ page }) => {
  await stubStatus(page, (s) => { s.wifi_setup = false; });
  await page.goto('/setup');
  await expect(page.locator('#save')).toBeDisabled();
  await expect(page.locator('#msg')).toHaveText('Wi-Fi setup is not available here.');
});

test('a timezone not in the list shows as "Other..." with the POSIX string', async ({ page }) => {
  await stubStatus(page, (s) => { s.timezone = 'NZST-12NZDT,M9.5.0,M4.1.1/3'; });
  await page.goto('/setup');
  await expect(page.locator('#tz option:checked')).toHaveText('Other...');
  await expect(page.locator('#tzc')).toBeVisible();
  await expect(page.locator('#tzc')).toHaveValue('NZST-12NZDT,M9.5.0,M4.1.1/3');
});

test('network names from a scan are shown as text, not HTML', async ({ page }) => {
  await page.route('**/api/wifi/scan', (route) => route.fulfill({ json: { networks: [{ ssid: '<img src=x onerror=alert(1)>', rssi: -50, secure: false }] } }));
  await page.goto('/setup');
  await page.getByRole('button', { name: 'Find networks' }).click();
  await expect(page.locator('#nets li')).toHaveCount(1);
  await expect(page.locator('#nets img')).toHaveCount(0);
  await page.locator('#nets li').click();
  await expect(page.locator('#ssid')).toHaveValue('<img src=x onerror=alert(1)>');
});

test('scan results: none found, scan failed', async ({ page }) => {
  let fail = false;
  await page.route('**/api/wifi/scan', (route) => fail ? route.abort('connectionreset') : route.fulfill({ json: { networks: [] } }));
  await page.goto('/setup');
  await page.getByRole('button', { name: 'Find networks' }).click();
  await expect(page.locator('#nets')).toHaveText('None found');
  fail = true;
  await page.getByRole('button', { name: 'Find networks' }).click();
  await expect(page.locator('#nets')).toHaveText('Scan failed');
  await expect(page.getByRole('button', { name: 'Find networks' })).toBeVisible();
});

test('a refused save shows the device message', async ({ page }) => {
  await page.route('**/api/wifi', (route) => route.fulfill({ status: 500, json: { ok: false, error: 'could not save' } }));
  await page.goto('/setup');
  await page.locator('#ssid').fill('Home');
  await page.locator('#save').click();
  await expect(page.locator('#msg')).toHaveText('Not saved: could not save');
  await expect(page.locator('#save')).toBeEnabled();
});

test('the device not answering', async ({ page }) => {
  await page.route('**/api/status', (route) => route.abort('connectionreset'));
  await page.goto('/setup');
  await expect(page.locator('#now')).toHaveText('Could not reach Aquarium HQ.');
});
