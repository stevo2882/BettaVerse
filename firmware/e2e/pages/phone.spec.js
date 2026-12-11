// The phone page (/) with some API replies stubbed (page.route), to reach states the real
// device rarely gives: error replies, dropped connections, storage failure, old ages.
// The page and every unstubbed request still go to a real simulator.
const { test, expect, readContract } = require('../fixtures');

const reading = (page) => page.locator('#rform');

// Answers matching requests with fn(route, n) (n counts from 1); the rest go to the simulator.
async function stub(page, pattern, fn, method) {
  const seen = [];
  await page.route(pattern, async (route) => {
    if (method && route.request().method() !== method) return route.fallback();
    seen.push(route.request());
    return fn(route, seen.length);
  });
  return seen;
}
const json = (status, body) => (route) => route.fulfill({ status, json: body });

async function logPh(page, value) {
  await page.goto('/');
  await expect(page.locator('#metric option').first()).toHaveText('pH');
  await page.locator('#value').fill(String(value));
  await reading(page).getByRole('button', { name: 'Save' }).click();
}

test.describe('Log a reading', () => {
  test('the hint uses the thresholds from /api/metrics, not copies', async ({ page }) => {
    await page.goto('/');
    await page.locator('#value').fill('7.2');
    await expect(page.locator('#rhint')).toHaveText('OK (OK range 6.5-7.5)');
    await page.locator('#value').fill('15');
    await expect(page.locator('#rhint')).toHaveText('Must be 0-14');

    await stub(page, '**/api/metrics', async (route) => {
      const r = await route.fetch();
      const m = await r.json();
      m.metrics.find((x) => x.key === 'ph').ok_max = 7.0;
      await route.fulfill({ response: r, json: m });
    });
    await page.reload();
    await page.locator('#value').fill('7.2');
    await expect(page.locator('#rhint')).toHaveText('WARNING (OK range 6.5-7)');
  });

  test('a 400 shows the device message and is not retried', async ({ page }) => {
    const seen = await stub(page, '**/api/readings', json(400, { ok: false, error: 'ph must be between 0 and 14' }), 'POST');
    await logPh(page, 7);
    await expect(page.locator('#rhint')).toHaveText('Not saved: ph must be between 0 and 14');
    await expect(reading(page).getByRole('button')).toBeEnabled();
    expect(seen).toHaveLength(1);
  });

  test('5xx replies are retried with the same client_ref until one gets through', async ({ page, api }) => {
    const seen = await stub(page, '**/api/readings', (route, n) =>
      n < 3 ? route.fulfill({ status: 503, json: { ok: false, error: 'storage error: not saved' } }) : route.fallback(), 'POST');
    await logPh(page, 7.1);
    await expect(page.locator('#rhint')).toHaveText('Saved', { timeout: 10000 });
    const refs = seen.map((r) => r.postDataJSON().client_ref);
    expect(refs).toHaveLength(3);
    expect(new Set(refs).size).toBe(1);
    expect((await (await api.get('/api/readings')).json()).readings).toHaveLength(1);
  });

  test('no connection at all: three tries, then "no connection", and Save works again', async ({ page }) => {
    const seen = await stub(page, '**/api/readings', (route) => route.abort('connectionreset'), 'POST');
    await logPh(page, 7);
    await expect(page.locator('#rhint')).toHaveText('Not saved: no connection', { timeout: 10000 });
    expect(seen).toHaveLength(3);
    await expect(reading(page).getByRole('button')).toBeEnabled();
  });

  test('"Already saved" for a duplicate; Save is disabled while saving', async ({ page }) => {
    let release;
    const gate = new Promise((r) => { release = r; });
    await stub(page, '**/api/readings', async (route) => { await gate; await route.fulfill({ status: 200, json: { ok: true, duplicate: true } }); }, 'POST');
    await logPh(page, 7);
    await expect(page.locator('#rhint')).toHaveText('Saving...');
    await expect(reading(page).getByRole('button')).toBeDisabled();
    release();
    await expect(page.locator('#rhint')).toHaveText('Already saved');
    await expect(reading(page).getByRole('button')).toBeEnabled();
  });
});

test('regression: a double tap on Save stored two readings (the same save within 2 s reuses its client_ref)', async ({ page }) => {
  const seen = await stub(page, '**/api/readings', (route) => route.fulfill({ status: 201, json: { ok: true, duplicate: false } }), 'POST');
  await logPh(page, 7.2);
  await expect(page.locator('#rhint')).toHaveText('Saved');
  await reading(page).getByRole('button', { name: 'Save' }).click();   // a second tap, after the reply
  await expect.poll(() => seen.length).toBe(2);
  await page.locator('#value').fill('7.3');
  await reading(page).getByRole('button', { name: 'Save' }).click();
  await expect.poll(() => seen.length).toBe(3);
  const refs = seen.map((r) => r.postDataJSON().client_ref);
  expect(refs[1]).toBe(refs[0]);
  expect(refs[2]).not.toBe(refs[0]);
});

test.describe('Summary states', () => {
  test('an empty device', async ({ page }) => {
    await page.goto('/');
    await expect(page.locator('#overall')).toHaveText('No data');
    await expect(page.locator('#tiles .tile')).toHaveCount(5);
    await expect(page.locator('#tiles .tile .v').first()).toHaveText('--');
    await expect(page.locator('#change')).toHaveText('Last water change: none logged. Last fed: none logged');
    await expect(page.locator('#recent')).toHaveText('Nothing logged yet');
    await expect(page.locator('#warn')).toHaveText('');
  });

  test('statuses, ages (incl. undated) and a storage failure', async ({ page }) => {
    const s = JSON.parse(readContract('summary_ok.json'));
    s.storage_ok = false;
    await stub(page, '**/api/summary', json(200, s));
    await page.goto('/');
    await expect(page.locator('#overall')).toHaveText('WARNING');
    await expect(page.locator('#overall')).toHaveClass(/warning/);
    await expect(page.locator('#warn')).toHaveText('Storage error on the device: saving may fail.');
    const ph = page.locator('#tiles .tile', { hasText: 'pH' });
    await expect(ph).toHaveClass(/warning/);
    await expect(ph.locator('.v')).toHaveText('7.8');
    await expect(ph.locator('.m')).toHaveText('Manual - 2 h ago');
    await expect(page.locator('#tiles .tile', { hasText: 'Nitrite' }).locator('.m')).toHaveText('Manual - before restart');
    await expect(page.locator('#tiles .tile', { hasText: 'Nitrate' }).locator('.m')).toHaveText('Import - 26 h ago');
    await expect(page.locator('#change')).toHaveText('Last water change: 3 d ago. Last fed: 5 h ago');
  });

  test('a live temperature probe, then a missing one', async ({ page }) => {
    const s = JSON.parse(readContract('summary_ok.json'));   // probe: ok
    await stub(page, '**/api/summary', json(200, s));
    await page.goto('/');
    const temp = page.locator('#tiles .tile', { hasText: 'Temperature' });
    await expect(temp.locator('.m')).toHaveText('Probe - live');
    await expect(page.locator('#warn')).toHaveText('');
    s.probe = 'missing';
    s.storage_ok = false;   // the stub sends s as it is at each request
    await page.reload();
    await expect(temp.locator('.m')).toHaveText('Sensor - 45 s ago');
    await expect(page.locator('#warn')).toHaveText('Storage error on the device: saving may fail. ' +
      'Temperature probe not answering: check its plug. The temperature shown is the last stored one.');
  });

  test('regression: a warning reading was shown rounded into the OK range (pH 7.55 as 7.5)', async ({ page, api }) => {
    await api.post('/api/readings', { data: { metric: 'ph', value: 7.55 } });
    await api.post('/api/readings', { data: { metric: 'temperature_f', value: 82.05 } });
    await api.post('/api/readings', { data: { metric: 'nitrate_ppm', value: 20 } });
    await page.goto('/');
    const ph = page.locator('#tiles .tile', { hasText: 'pH' });
    await expect(ph).toHaveClass(/warning/);
    await expect(ph.locator('.v')).toHaveText('7.55');
    const temp = page.locator('#tiles .tile', { hasText: 'Temperature' });
    await expect(temp).toHaveClass(/warning/);
    await expect(temp.locator('.v')).toHaveText('82.05 °F');
    await expect(page.locator('#tiles .tile', { hasText: 'Nitrate' }).locator('.v')).toHaveText('20 ppm');
    await expect(page.locator('#recent')).toContainText('pH 7.55');
    await expect(page.locator('#tsum')).toContainText('Latest 7.55, ');   // Trends: pH by default
  });

  test('the device not answering shows Offline', async ({ page }) => {
    await stub(page, '**/api/summary', json(500, { ok: false, error: 'x' }));
    await page.goto('/');
    await expect(page.locator('#overall')).toHaveText('Offline');
    await expect(page.locator('#overall')).toHaveClass(/alert/);
  });

  test('regression: ammonia\'s chart had no OK band and its 0 ppm points sat on the low label', async ({ page, api }) => {
    await api.post('/api/readings', { data: { metric: 'ammonia_ppm', value: 0 } });
    await api.post('/api/readings', { data: { metric: 'ammonia_ppm', value: 0 } });
    await page.goto('/');
    await page.locator('#tmetric').selectOption('Ammonia');
    await expect(page.locator('#tsum')).toContainText('Latest 0 ppm');
    const ok = page.locator('#chart rect[fill="#2b4643"]');   // the OK band's colour
    await expect(ok).toHaveCount(1);
    const top = +(await ok.getAttribute('y')), bottom = top + +(await ok.getAttribute('height'));
    const pts = (await page.locator('#chart polyline').getAttribute('points')).split(' ').map((p) => +p.split(',')[1]);
    for (const y of pts) {
      expect(y).toBeGreaterThanOrEqual(top);
      expect(y).toBeLessThanOrEqual(bottom);
      expect(y).toBeLessThanOrEqual(160 - 20);   // above the low label's row (y 143-155)
    }
  });

  test('a failed trend says so', async ({ page }) => {
    await stub(page, '**/api/trend?**', (route) => route.abort('connectionreset'));
    await page.goto('/');
    await expect(page.locator('#tsum')).toHaveText('Could not load the trend');
  });
});

test('a failed remove shows the reason and keeps the entry', async ({ page, api }) => {
  await api.post('/api/readings', { data: { metric: 'ph', value: 7.0 } });
  await stub(page, '**/api/void', json(404, { ok: false, error: 'no reading or care event with that id' }));
  await page.goto('/');
  await page.locator('#recent').getByRole('button', { name: 'Remove' }).click();
  await expect(page.locator('#warn')).toHaveText('Not removed: no reading or care event with that id');
  await expect(page.locator('#recent li')).toHaveCount(1);
  await expect(page.locator('#recent').getByRole('button', { name: 'Remove' })).toBeEnabled();
});

test.describe('Import a CSV', () => {
  test('no file picked', async ({ page }) => {
    await page.goto('/');
    await page.locator('#iform').getByRole('button', { name: 'Import' }).click();
    await expect(page.locator('#ihint')).toHaveText('Pick a CSV file first');
  });

  test('a long file goes in 100-row pieces with the header and line numbers; totals add up', async ({ page }) => {
    const header = 'type,metric_or_event,value,epoch';
    const rows = Array.from({ length: 250 }, (_, i) => `reading,ph,7.0,${1767000000 + i}`);
    const seen = await stub(page, '**/api/import?**', (route, n) => route.fulfill({
      status: 200,
      json: n === 2
        ? { ok: true, stored: 99, duplicates: 0, undated: 0, rejected: 1, errors: [{ line: 150, error: 'ph must be between 0 and 14' }] }
        : { ok: true, stored: n === 1 ? 100 : 50, duplicates: 0, undated: 0, rejected: 0, errors: [] },
    }));
    await page.goto('/');
    await page.locator('#ifile').setInputFiles({ name: 'tank.csv', mimeType: 'text/csv', buffer: Buffer.from([header, ...rows, ''].join('\n')) });
    await page.locator('#iform').getByRole('button', { name: 'Import' }).click();
    await expect(page.locator('#ihint')).toHaveText('Done: 249 added, 0 already here, 1 rejected (line 150: ph must be between 0 and 14)');
    await expect(page.locator('#ihint')).toHaveClass(/warning/);
    expect(seen.map((r) => new URL(r.url()).search)).toEqual(['?line=2', '?line=102', '?line=202&done=1']);
    for (const r of seen) {
      expect(r.headers()['content-type']).toBe('text/csv');
      expect(r.postData().split('\n')[0]).toBe(header);
    }
    expect(seen[0].postData().split('\n')[1]).toBe(rows[0]);
    expect(seen[2].postData().split('\n')[1]).toBe(rows[200]);
  });

  test('a refused piece stops the import and says retrying is safe', async ({ page }) => {
    await stub(page, '**/api/import?**', json(400, { ok: false, error: 'send at most 500 rows at a time' }));
    await page.goto('/');
    await page.locator('#ifile').setInputFiles({ name: 'x.csv', mimeType: 'text/csv', buffer: Buffer.from('type,metric_or_event,value,epoch\nreading,ph,7,1767000000\n') });
    await page.locator('#iform').getByRole('button', { name: 'Import' }).click();
    await expect(page.locator('#ihint')).toHaveText('Import stopped: send at most 500 rows at a time. Importing the file again is safe.');
  });
});

test.describe('microSD card', () => {
  test.use({ scenario: 'cardmissing' });

  test('a missing card says where saving goes and what to do', async ({ page }) => {
    await page.goto('/');
    await expect(page.locator('#cwarn')).toHaveText(/^The microSD card the readings are kept on isn't in: saving to the device's flash\./);
  });

  // One page load per state: a reload while the page is still fetching makes WebKit log the
  // cancelled requests as console errors.
  for (const [card, text] of [['failed', /^The microSD card can't be used/], ['ok', /^$/]]) {
    test(`a card ${card == 'ok' ? 'in use: no notice' : 'that fails'} (stubbed status)`, async ({ page, api }) => {
      const real = await (await api.get('/api/status')).json();
      await page.route('**/api/status', (route) => route.fulfill({ json: { ...real, storage: { ...real.storage, card } } }));
      await page.goto('/');
      await expect(page.locator('#unow')).not.toHaveText('Checking...');   // the status has been read
      await expect(page.locator('#cwarn')).toHaveText(text);
    });
  }
});
