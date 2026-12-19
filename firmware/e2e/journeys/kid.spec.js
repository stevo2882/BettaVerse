// Kid mode on the phone page, against the real simulator: the card shows only while it's
// on, and turns it off (a forgotten PIN).
const { test, expect } = require('../fixtures');

test('no kid mode: no card', async ({ page }) => {
  await page.goto('/');
  await expect(page.locator('#pnow')).toContainText('No password');   // the page has read the status
  await expect(page.locator('#kcard')).toBeHidden();
});

test.describe('kid mode on', () => {
  test.use({ simEnv: { AQUARIUM_KID_PIN: '1234' } });

  test('turn it off from the phone', async ({ page, api }) => {
    await page.goto('/');
    await expect(page.locator('#kcard')).toBeVisible();
    await page.locator('#koff').click();
    await expect(page.locator('#khint')).toHaveText('Kid mode is off. The screen opens in a few seconds.');
    expect((await (await api.get('/api/status')).json()).kid_mode).toBe(false);
  });
});
