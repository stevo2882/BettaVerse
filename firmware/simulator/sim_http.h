#pragma once
// A tiny HTTP/1.1 server for the simulator, so the phone page and the JSON API
// (web_api.cpp, the same code the board runs) can be tried in a browser on the Mac.
// Single-threaded: poll it from the main loop. Local connections only.
#include "web_api.h"

bool sim_http_begin(int port);
void sim_http_stop();   // stop listening (sim_http_begin again to come back)
// Answers any waiting requests. make_env gives the store and state for each request.
void sim_http_poll(WebEnv (*make_env)());

// sim_api.cpp: answers waiting requests against the simulator's store (main loop).
void sim_api_poll();
