// The device password on the phone and setup pages, against the real simulator.
const { test, expect } = require('../fixtures');

async function logPh(page, value) {
  await page.locator('#metric').selectOption({ label: 'pH' });
  await page.locator('#value').fill(String(value));
  await page.locator('#rform').getByRole('button', { name: 'Save' }).click();
}

test('set a password on the phone page, then remove it', async ({ page, api }) => {
  await page.goto('/');
  await expect(page.locator('#pnow')).toHaveText('No password: anyone on your home Wi-Fi can save or change settings.');
  await expect(page.locator('#premove')).toBeHidden();
  await page.locator('#pnew').fill('short');
  await page.locator('#pform').getByRole('button', { name: 'Save' }).click();
  await expect(page.locator('#phint')).toHaveText('Use 8-64 characters');

  await page.locator('#pnew').fill('fishfood42');
  await page.locator('#pform').getByRole('button', { name: 'Save' }).click();
  await expect(page.locator('#phint')).toHaveText('Password saved. Other phones log in with it.');
  await expect(page.locator('#pnow')).toHaveText('Password on: saving from a phone needs it. This phone is logged in.');
  expect((await (await api.get('/api/status')).json()).password_set).toBe(true);
  // this phone keeps saving without being asked
  await logPh(page, 7.0);
  await expect(page.locator('#rhint')).toHaveText('Saved');
  await expect(page.locator('#lcard')).toBeHidden();

  await page.locator('#premove').click();   // confirm() is accepted by the fixture
  await expect(page.locator('#phint')).toHaveText('Password removed.');
  await expect(page.locator('#pnow')).toContainText('No password');
  expect((await (await api.get('/api/status')).json()).password_set).toBe(false);
});

test.describe('a password set on the device', () => {
  test.use({ password: 'fishfood42' });

  test('a save asks for it once, then works; Cancel leaves it unsaved', async ({ page, api }) => {
    await page.goto('/');
    await expect(page.locator('#pnow')).toHaveText('Password on: saving from a phone needs it.');
    await logPh(page, 7.1);
    await expect(page.locator('#lcard')).toBeVisible();
    await page.locator('#lcancel').click();
    await expect(page.locator('#rhint')).toHaveText('Not saved: not logged in');
    await expect(page.locator('#lcard')).toBeHidden();

    await logPh(page, 7.1);
    await page.locator('#lpass').fill('fishfood41');
    await page.locator('#lform').getByRole('button', { name: 'Log in' }).click();
    await expect(page.locator('#lhint')).toHaveText('wrong password');
    await page.locator('#lpass').fill('fishfood42');
    await page.locator('#lform').getByRole('button', { name: 'Log in' }).click();
    await expect(page.locator('#rhint')).toHaveText('Saved');
    await expect(page.locator('#lcard')).toBeHidden();
    const r = (await (await api.get('/api/readings')).json()).readings;
    expect(r).toMatchObject([{ metric: 'ph', value: 7.1 }]);

    // after a reload the phone is still logged in; "Log out here" forgets it
    await page.reload();
    await expect(page.locator('#pnow')).toContainText('This phone is logged in.');
    await logPh(page, 7.2);
    await expect(page.locator('#rhint')).toHaveText('Saved');
    await page.locator('#plogout').click();
    await expect(page.locator('#plogout')).toBeHidden();
    await logPh(page, 7.3);
    await expect(page.locator('#lcard')).toBeVisible();
  });

  test('the setup page needs it to change Wi-Fi', async ({ page, api }) => {
    await page.goto('/setup');
    await expect(page.locator('#dlabel')).toHaveText('Device password');
    await page.locator('#ssid').fill('SimNet');
    await page.locator('#dpass').fill('not-the-one');
    await page.getByRole('button', { name: 'Save and connect' }).click();
    await expect(page.locator('#msg')).toHaveText('Not saved: device password: wrong password');
    await page.locator('#dpass').fill('fishfood42');
    await page.locator('#tz').selectOption({ label: 'US Central' });
    await page.getByRole('button', { name: 'Save and connect' }).click();
    await expect(page.locator('#msg')).toHaveText(/^Connected\./, { timeout: 10000 });
    expect((await (await api.get('/api/status')).json()).timezone).toBe('CST6CDT,M3.2.0,M11.1.0');
  });
});

test.describe('first setup', () => {
  test.use({ scenario: 'setup' });

  test('the setup page can set a device password with the Wi-Fi', async ({ page, api }) => {
    await page.goto('/setup');
    await expect(page.locator('#dlabel')).toHaveText('Device password (optional)');
    await page.locator('#ssid').fill('SimNet');
    await page.locator('#pass').fill('longenough');
    await page.locator('#dpass').fill('fishfood42');
    await page.getByRole('button', { name: 'Save and connect' }).click();
    await expect(page.locator('#msg')).toHaveText(/^Connected\./, { timeout: 10000 });
    const s = await (await api.get('/api/status')).json();
    expect(s.password_set).toBe(true);
    expect(s.wifi.ssid).toBe('SimNet');
    expect((await api.post('/api/readings', { data: { metric: 'ph', value: 7 } })).status()).toBe(401);
  });
});
