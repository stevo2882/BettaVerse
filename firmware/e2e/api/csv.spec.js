// GET /api/export.csv and POST /api/import: headers, round trips, deduplication, rejects.
const { test, expect, readContract, NOW } = require('../fixtures');

const HEADER = readContract('export.csv').split('\n')[0];
const importCsv = (api, csv, query = '') =>
  api.post(`/api/import${query}`, { data: csv, headers: { 'content-type': 'text/csv' } });

test('export is a CSV download with the contract header', async ({ api }) => {
  const r = await api.get('/api/export.csv');
  expect(r.status()).toBe(200);
  expect(r.headers()['content-type']).toBe('text/csv; charset=utf-8');
  expect(r.headers()['content-disposition']).toBe('attachment; filename="aquarium-hq.csv"');
  expect((await r.text()).split('\n')[0]).toBe(HEADER);
});

test("re-importing the device's own export stores nothing", async ({ api }) => {
  await api.post('/api/readings', { data: { metric: 'ph', value: 7.1 } });
  await api.post('/api/readings', { data: { metric: 'temperature_f', value: 78.5 } });
  await api.post('/api/care-events', { data: { event_type: 'water_change', amount_percent: 30 } });
  const csv = await (await api.get('/api/export.csv')).text();
  expect(csv.trim().split('\n')).toHaveLength(4);
  const r = await importCsv(api, csv, '?done=1');
  expect(r.status()).toBe(200);
  expect(await r.json()).toMatchObject({ ok: true, stored: 0, duplicates: 3, undated: 0, rejected: 0 });
});

test('import stores new rows, reports undated and rejected ones by line', async ({ api }) => {
  const old = NOW - 10 * 86400;
  const csv = [
    'type,metric_or_event,value,epoch,unit',
    `reading,nitrate_ppm,15,${old},ppm`,          // line 2: stored
    `reading,ph,15,${old},pH`,                    // line 3: rejected, out of range
    'reading,ph,7.0,,pH',                         // line 4: undated
    `reading,ph,7.0,${old},C`,                    // line 5: rejected, wrong unit
    `care,water_change,25,${old},`,               // line 6: stored
  ].join('\n');
  const r = await importCsv(api, csv, '?done=1');
  expect(r.status()).toBe(200);
  const j = await r.json();
  expect(j).toMatchObject({ ok: true, stored: 2, duplicates: 0, undated: 1, rejected: 2 });
  expect(j.errors.map((e) => e.line)).toEqual([3, 5]);
  // An old import doesn't become "latest" over newer data, but with nothing newer it is.
  const nitrate = (await (await api.get('/api/readings?metric=nitrate_ppm')).json()).readings[0];
  expect(nitrate).toMatchObject({ value: 15, source_type: 'import', time: old });
});

test('line= offsets the reported line numbers (imports sent in pieces)', async ({ api }) => {
  const r = await importCsv(api, `type,metric_or_event,value,epoch\nreading,ph,99,${NOW - 60}`, '?line=40');
  expect((await r.json()).errors).toEqual([{ line: 40, error: 'ph must be between 0 and 14' }]);
});

test('bad imports: missing columns or more than 500 rows are 400', async ({ api }) => {
  const noCols = await importCsv(api, 'foo,bar\n1,2');
  expect(noCols.status()).toBe(400);
  expect((await noCols.json()).ok).toBe(false);
  const rows = Array.from({ length: 501 }, (_, i) => `reading,ph,7.0,${NOW - 1000 - i}`);
  const big = await importCsv(api, ['type,metric_or_event,value,epoch', ...rows].join('\n'));
  expect(big.status()).toBe(400);
  expect(await big.json()).toEqual({ ok: false, error: 'send at most 500 rows at a time' });
  expect((await (await api.get('/api/readings')).json()).readings).toEqual([]);
});
