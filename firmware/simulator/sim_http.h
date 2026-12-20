#pragma once
// A tiny HTTP/1.1 server for the simulator, so the phone page and the JSON API
// (web_api.cpp, the same code the board runs) can be tried in a browser on the computer.
// Single-threaded: poll it from the main loop. Local connections only.
#include "web_api.h"

bool sim_http_begin(int port);
void sim_http_stop();   // stop listening (sim_http_begin again to come back)
// Answers any waiting requests. make_env gives the store and state for each request.
void sim_http_poll(WebEnv (*make_env)());

// sim_api.cpp: answers waiting requests against the simulator's store (main loop).
void sim_api_poll();
// AQUARIUM_TAPS "remove:<metric>": removes every reading of that metric, as the phone's
// Remove would (a void record each). Returns how many; -1 for an unknown metric.
int sim_api_remove_metric(const char* key);
