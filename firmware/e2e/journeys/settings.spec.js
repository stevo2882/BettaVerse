// The "Names and temperature probe" card on the phone page, against the real simulator.
const { test, expect } = require('../fixtures');

const save = (page) => page.locator('#sform').getByRole('button', { name: 'Save' });

test('name the tank and the fish', async ({ page, api }) => {
  await page.goto('/');
  await expect(page.locator('#tank')).toHaveText('Betta tank');
  await expect(page.locator('#sfish')).toHaveValue('Bubbles');
  await page.locator('#stank').fill(' Finn\u2019s tank ');   // as an iPhone types it
  await page.locator('#sfish').fill('Finn');
  await save(page).click();
  await expect(page.locator('#shint')).toHaveText('Saved. The screen shows it in a few seconds.');
  await expect(page.locator('#tank')).toHaveText("Finn's tank");
  expect(await (await api.get('/api/settings')).json()).toMatchObject({ tank_name: "Finn's tank", fish_name: 'Finn', probe_pin: null });
  await page.reload();
  await expect(page.locator('#sfish')).toHaveValue('Finn');
});

test('a name the screen cannot show is refused, and can be corrected', async ({ page }) => {
  await page.goto('/');
  await expect(page.locator('#sfish')).toHaveValue('Bubbles');
  await page.locator('#sfish').fill('Ren\u00e9');
  await save(page).click();
  await expect(page.locator('#shint')).toContainText('Not saved: fish_name must be 1-16 characters');
  await page.locator('#sfish').fill('Rene');
  await save(page).click();
  await expect(page.locator('#shint')).toContainText('Saved.');
});

test.describe('with a probe on GPIO 17', () => {
  test.use({ simEnv: { AQUARIUM_PROBE: '1', AQUARIUM_PROBE_PIN: '-1' } });

  test('pick its pin: the page says when it works', async ({ page }) => {
    await page.goto('/');
    await expect(page.locator('#spin')).toHaveValue('');
    await page.locator('#spin').selectOption('GPIO 17');
    await save(page).click();
    await expect(page.locator('#shint')).toHaveText('Saved. The probe is working.', { timeout: 15000 });
    await expect(page.locator('#tiles')).toContainText('Probe - live');
  });

  test('the wrong pin: the page says nothing answers', async ({ page }) => {
    await page.goto('/');
    await expect(page.locator('#spin')).toHaveValue('');
    await page.locator('#spin').selectOption('GPIO 6');
    await save(page).click();
    await expect(page.locator('#shint')).toContainText('no probe answers on GPIO 6', { timeout: 25000 });
  });
});
