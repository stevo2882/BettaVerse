// Fuzz target: phone requests through web_handle() (web_api.cpp, api_json.cpp) against a real
// store. The input is up to 8 requests separated by 0x1E, run in order on one fresh store;
// each is "METHOD /path?query" on the first line, then the body. Every reply must have a
// known status, JSON replies must parse (errors as {"ok":false,"error":...}), a CSV export
// must start with its header, and the store must keep answering.
#include "fuzz_support.h"
#include "api_json.h"
#include "web_api.h"
#include <ArduinoJson.h>
#include <string.h>

static std::string scan() { return R"({"networks":[]})"; }
static bool save_wifi(const char*, const char*, const char*, char*, size_t) { return true; }

static void check_reply(const WebResponse& res) {
  const int ok[] = {200, 201, 302, 400, 404, 405, 413, 500, 503};
  bool known = false;
  for (int s : ok) known = known || res.status == s;
  FUZZ_CHECK(known);
  if (res.status == 302) FUZZ_CHECK(!res.location.empty());
  if (!strcmp(res.type, "application/json") && !res.stream_csv) {
    JsonDocument d;
    FUZZ_CHECK(!deserializeJson(d, res.body));
    if (res.status >= 400) FUZZ_CHECK((d["ok"] == false && d["error"].is<const char*>()));
  }
}

static void collect(void* ctx, const char* data, size_t n) { ((std::string*)ctx)->append(data, n); }

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  Store store;
  FUZZ_CHECK(store.open(fuzz::fresh_dir().c_str()));
  WebEnv env = {};
  env.store = &store;
  env.now = fuzz::NOW;
  Settings settings;   // starts from the defaults each time: no file left from the last input
  remove((fuzz::base_dir() + "/settings.txt").c_str());
  settings.begin(fuzz::base_dir().c_str(), "Betta tank", "Bubbles", -1);
  env.settings = &settings;
  snprintf(env.net.hostname, sizeof env.net.hostname, "aquarium");
  snprintf(env.net.timezone, sizeof env.net.timezone, "UTC0");
  env.scan_json = scan;
  env.save_wifi = save_wifi;

  std::string all((const char*)data, size);
  size_t pos = 0;
  for (int n = 0; n < 8 && pos <= all.size(); n++) {
    size_t end = all.find('\x1e', pos);
    if (end == std::string::npos) end = all.size();
    std::string one = all.substr(pos, end - pos);
    pos = end + 1;

    WebRequest req;
    size_t nl = one.find('\n');
    std::string first = one.substr(0, nl);
    req.body = nl == std::string::npos ? "" : one.substr(nl + 1);
    size_t sp = first.find(' ');
    req.method = first.substr(0, sp);
    std::string target = sp == std::string::npos ? "/" : first.substr(sp + 1);
    size_t q = target.find('?');
    req.path = target.substr(0, q);
    if (q != std::string::npos) req.query = target.substr(q + 1);

    WebResponse res;
    web_handle(req, env, &res);
    check_reply(res);
    if (res.stream_csv) {
      std::string csv;
      web_stream_csv(store, collect, &csv);
      FUZZ_CHECK(csv.compare(0, strlen(api_csv_header()), api_csv_header()) == 0);
    }
    env.now.epoch += 60;
    env.now.up_s += 60;
  }
  WebRequest req;
  req.method = "GET";
  req.path = "/api/summary";
  WebResponse res;
  web_handle(req, env, &res);
  FUZZ_CHECK(res.status == 200);
  check_reply(res);
  return 0;
}
