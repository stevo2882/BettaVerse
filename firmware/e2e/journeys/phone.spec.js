// The phone page against the real simulator, nothing stubbed: what someone logging their
// tank on a phone does, checked on the page and through the API.
const { test, expect, NOW } = require('../fixtures');
const fs = require('fs');
const os = require('os');
const path = require('path');

const saveButton = (page, form) => page.locator(form).getByRole('button', { name: 'Save' });

async function logReading(page, label, value) {
  await page.locator('#metric').selectOption({ label });
  await page.locator('#value').fill(String(value));
  await saveButton(page, '#rform').click();
}

async function readings(api) {
  return (await (await api.get('/api/readings')).json()).readings;
}

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.locator('#overall')).toHaveText('No data');
});

test('log a reading: the tile shows it with the status the device computed', async ({ page, api }) => {
  await logReading(page, 'pH', 7.8);
  await expect(page.locator('#rhint')).toHaveText('Saved');
  const tile = page.locator('#tiles .tile', { hasText: 'pH' });
  await expect(tile.locator('.v')).toHaveText('7.8');
  await expect(tile).toHaveClass(/warning/);
  await expect(tile.locator('.m')).toHaveText(/^Manual - \d+ s ago$/);
  await expect(page.locator('#overall')).toHaveText('WARNING');
  await expect(page.locator('#recent li').first()).toContainText('pH 7.8');
  await expect(page.locator('#tsum')).toContainText('Latest 7.8, ');
  expect(await readings(api)).toMatchObject([{ metric: 'ph', value: 7.8, status: 'warning', source_id: 'phone' }]);
});

test('temperature: unit shown, stored in °F', async ({ page, api }) => {
  await page.locator('#metric').selectOption({ label: 'Temperature' });
  await expect(page.locator('#unit')).toHaveText('°F');
  await logReading(page, 'Temperature', 78.5);
  await expect(page.locator('#rhint')).toHaveText('Saved');
  await expect(page.locator('#tiles .tile', { hasText: 'Temperature' }).locator('.v')).toHaveText('78.5 °F');
  expect((await readings(api))[0]).toMatchObject({ unit: '°F', status: 'ok' });
});

test('care events: every type saves; water change keeps its percent; last fed updates', async ({ page, api }) => {
  const types = await page.locator('#ctype option').evaluateAll((os) => os.map((o) => o.value));
  expect(types).toEqual(expect.arrayContaining(['water_change', 'feeding', 'medication', 'filter_maintenance', 'tank_clean']));
  for (const t of types) {
    await page.locator('#ctype').selectOption(t);
    await expect(page.locator('#amount')).toBeVisible({ visible: t === 'water_change' });
    if (t === 'water_change') await page.locator('#amount').fill('30');
    await saveButton(page, '#cform').click();
    await expect(page.locator('#chint')).toHaveText('Saved');
  }
  await expect(page.locator('#change')).toHaveText(/Last water change: \d+ s ago\. Last fed: \d+ s ago/);
  await expect(page.locator('#recent')).toContainText('Water change 30%');
  const care = (await (await api.get('/api/care-events')).json()).care_events;
  expect(care.map((e) => e.event_type).sort()).toEqual([...types].sort());
  expect(care.find((e) => e.event_type === 'water_change').amount_percent).toBe(30);
});

test('remove an entry: gone from the list, the earlier value is latest again', async ({ page, api }) => {
  await logReading(page, 'pH', 7.0);
  await expect(page.locator('#rhint')).toHaveText('Saved');
  await logReading(page, 'pH', 8.4);
  await expect(page.locator('#recent li')).toHaveCount(2);
  await expect(page.locator('#tiles .tile', { hasText: 'pH' })).toHaveClass(/alert/);

  await page.locator('#recent li', { hasText: 'pH 8.4' }).getByRole('button', { name: 'Remove' }).click();   // confirm() accepted
  await expect(page.locator('#recent li')).toHaveCount(1);
  await expect(page.locator('#recent')).not.toContainText('8.4');
  const tile = page.locator('#tiles .tile', { hasText: 'pH' });
  await expect(tile.locator('.v')).toHaveText('7.0');
  await expect(tile).toHaveClass(/ ok/);
  await expect(page.locator('#tsum')).toContainText('1 reading,');
  expect((await readings(api)).map((r) => r.value)).toEqual([7.0]);
});

test('an out-of-range value: the hint says so and nothing is sent', async ({ page, api }) => {
  const posts = [];
  page.on('request', (r) => { if (r.method() === 'POST') posts.push(r.url()); });
  await logReading(page, 'pH', 15);
  await expect(page.locator('#rhint')).toHaveText('Must be 0-14');
  await page.waitForTimeout(300);
  expect(posts).toEqual([]);
  expect(await readings(api)).toEqual([]);
});

test('a double tap on Save stores one reading', async ({ page, api }) => {
  // The simulator can answer between the two taps, so the second may be sent: it reuses
  // the first one's client_ref and the device stores nothing more.
  await page.locator('#value').fill('7.2');
  await saveButton(page, '#rform').dblclick();
  await expect(page.locator('#rhint')).toHaveText(/^(Saved|Already saved)$/);
  await page.waitForTimeout(500);
  expect(await readings(api)).toHaveLength(1);
});

test('a reply lost after the device stored it: the retry stores nothing more', async ({ page, api }) => {
  let dropped = 0;
  await page.route('**/api/readings', async (route) => {
    if (route.request().method() !== 'POST' || dropped) return route.fallback();
    dropped++;
    await route.fetch();                      // the simulator stores it...
    await route.abort('connectionreset');     // ...and the phone never hears back
  });
  await logReading(page, 'pH', 7.3);
  await expect(page.locator('#rhint')).toHaveText('Already saved', { timeout: 10000 });
  expect(await readings(api)).toHaveLength(1);
});

test('export the CSV, import it back (all already here), import a new row', async ({ page, api }) => {
  await logReading(page, 'pH', 7.1);
  await expect(page.locator('#rhint')).toHaveText('Saved');
  await page.locator('#ctype').selectOption('feeding');
  await saveButton(page, '#cform').click();
  await expect(page.locator('#chint')).toHaveText('Saved');

  const [download] = await Promise.all([page.waitForEvent('download'), page.getByRole('link', { name: 'Download CSV' }).click()]);
  expect(download.suggestedFilename()).toBe('aquarium-hq.csv');
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'aqhq-csv-'));
  try {
    const exported = path.join(dir, 'aquarium-hq.csv');
    await download.saveAs(exported);
    expect(fs.readFileSync(exported, 'utf8').trim().split('\n')).toHaveLength(3);

    await page.locator('#ifile').setInputFiles(exported);
    await page.locator('#iform').getByRole('button', { name: 'Import' }).click();
    await expect(page.locator('#ihint')).toHaveText('Done: 0 added, 2 already here');

    const extra = path.join(dir, 'extra.csv');
    fs.writeFileSync(extra, `type,metric_or_event,value,epoch\nreading,nitrate_ppm,15,${NOW - 3 * 86400}\n`);
    await page.locator('#ifile').setInputFiles(extra);
    await page.locator('#iform').getByRole('button', { name: 'Import' }).click();
    await expect(page.locator('#ihint')).toHaveText('Done: 1 added, 0 already here');
    await expect(page.locator('#recent')).toContainText('Nitrate 15 ppm');
    await expect(page.locator('#tiles .tile', { hasText: 'Nitrate' }).locator('.m')).toHaveText('Import - 3 d ago');
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
  expect(await readings(api)).toHaveLength(2);
});
