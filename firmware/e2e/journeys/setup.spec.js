// The setup hotspot against the real simulator (its Wi-Fi is faked: any network joins,
// except with the password "wrongpass").
const { test, expect } = require('../fixtures');

test.use({ scenario: 'setup' });

test('first setup: find the network, pick a timezone, connect', async ({ page, api }) => {
  await page.goto('/');
  await expect(page.getByRole('heading', { name: 'Aquarium HQ Wi-Fi setup' })).toBeVisible();
  await expect(page.locator('#now')).toContainText('No home network set yet.');
  await expect(page.locator('#now')).toContainText("You're on the setup hotspot");

  await page.getByRole('button', { name: 'Find networks' }).click();
  await page.locator('#nets li', { hasText: 'SimNet' }).click();
  await expect(page.locator('#ssid')).toHaveValue('SimNet');
  await expect(page.locator('#pass')).toBeFocused();
  await page.locator('#pass').fill('longenough');
  await page.locator('#tz').selectOption({ label: 'US Central' });
  await page.getByRole('button', { name: 'Save and connect' }).click();
  await expect(page.locator('#msg')).toHaveText(/^Connected\. The setup hotspot turns off/, { timeout: 10000 });
  await expect(page.locator('#now')).toContainText('Connected to SimNet');

  const s = await (await api.get('/api/status')).json();
  expect(s.wifi).toMatchObject({ connected: true, ssid: 'SimNet' });
  expect(s.timezone).toBe('CST6CDT,M3.2.0,M11.1.0');
});

test('a wrong password: the page says why and offers to try again', async ({ page }) => {
  await page.goto('/setup');
  await page.locator('#ssid').fill('SimNet');
  await page.locator('#pass').fill('wrongpass');
  await page.getByRole('button', { name: 'Save and connect' }).click();
  await expect(page.locator('#msg')).toHaveText('Not connected: wrong password? Check it and save again.', { timeout: 15000 });
  await expect(page.locator('#save')).toBeEnabled();
});
