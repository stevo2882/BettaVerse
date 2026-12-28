#include "sim_http.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <string>

static int g_listen = -1;

bool sim_http_begin(int port) {
  signal(SIGPIPE, SIG_IGN);   // Linux has no SO_NOSIGPIPE: a client hanging up mustn't kill the simulator
  g_listen = socket(AF_INET, SOCK_STREAM, 0);
  if (g_listen < 0) return false;
  int one = 1;
  setsockopt(g_listen, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  sockaddr_in a = {};
  a.sin_family = AF_INET;
  a.sin_port = htons((uint16_t)port);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (bind(g_listen, (sockaddr*)&a, sizeof a) < 0 || listen(g_listen, SOMAXCONN) < 0) {
    close(g_listen);
    g_listen = -1;
    return false;
  }
  fcntl(g_listen, F_SETFL, O_NONBLOCK);
  return true;
}

void sim_http_stop() {
  if (g_listen >= 0) close(g_listen);
  g_listen = -1;
}

static void send_all(int fd, const char* d, size_t n) {
  while (n) {
    ssize_t w = send(fd, d, n, 0);
    if (w <= 0) return;
    d += w;
    n -= (size_t)w;
  }
}

static const char* reason(int status) {
  switch (status) {
    case 200: return "OK";          case 201: return "Created";
    case 302: return "Found";       case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 429: return "Too Many Requests";
    case 404: return "Not Found";   case 405: return "Method Not Allowed";
    case 413: return "Payload Too Large";
    case 500: return "Internal Server Error";
    case 503: return "Service Unavailable";
    default:  return status < 400 ? "OK" : "Error";
  }
}

static void serve(int fd, WebEnv env) {
  timeval tv = {2, 0};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
#ifdef SO_NOSIGPIPE
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
  std::string in;
  char buf[4096];
  size_t head_end;
  while ((head_end = in.find("\r\n\r\n")) == std::string::npos) {
    ssize_t r = recv(fd, buf, sizeof buf, 0);
    if (r <= 0 || in.size() > 65536) return;
    in.append(buf, (size_t)r);
  }
  WebRequest req;
  size_t sp1 = in.find(' '), sp2 = in.find(' ', sp1 + 1);
  if (sp1 == std::string::npos || sp2 == std::string::npos) return;
  req.method = in.substr(0, sp1);
  std::string target = in.substr(sp1 + 1, sp2 - sp1 - 1);
  size_t q = target.find('?');
  req.path = target.substr(0, q);
  if (q != std::string::npos) req.query = target.substr(q + 1);
  size_t length = 0;
  for (size_t p = in.find("\r\n") + 2; p < head_end;) {
    size_t e = in.find("\r\n", p);
    std::string line = in.substr(p, e - p);
    if (strncasecmp(line.c_str(), "content-length:", 15) == 0) length = strtoul(line.c_str() + 15, nullptr, 10);
    if (strncasecmp(line.c_str(), "content-type:", 13) == 0) {
      size_t v = line.find_first_not_of(' ', 13);
      req.type = v == std::string::npos ? "" : line.substr(v);
    }
    if (strncasecmp(line.c_str(), "authorization:", 14) == 0) {
      size_t v = line.find_first_not_of(' ', 14);
      req.auth = v == std::string::npos ? "" : line.substr(v);
    }
    p = e + 2;
  }
  req.body = in.substr(head_end + 4);
  // The phone page sends imports in ~10 KB pieces; a firmware file is up to 3 MB.
  const size_t MAX_BODY = req.path == "/api/update" ? (4u << 20) : (1u << 20);
  bool too_big = length > MAX_BODY;
  while (!too_big && req.body.size() < length) {
    ssize_t r = recv(fd, buf, sizeof buf, 0);
    if (r <= 0) break;
    req.body.append(buf, (size_t)r);
  }

  WebResponse res;
  if (too_big) {   // never hand a cut-off body to the routes
    res.status = 413;
    res.type = "application/json";
    res.body = "{\"ok\":false,\"error\":\"request too large\"}";
  } else {
    web_handle(req, env, &res);
  }
  char head[512];
  int n = snprintf(head, sizeof head, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nConnection: close\r\nCache-Control: no-store\r\n",
                   res.status, reason(res.status), res.type);
  std::string h(head, (size_t)n);
  if (!res.location.empty()) h += "Location: " + res.location + "\r\n";
  if (!res.attachment.empty()) h += "Content-Disposition: attachment; filename=\"" + res.attachment + "\"\r\n";
  if (!res.stream_csv) h += "Content-Length: " + std::to_string(res.body.size()) + "\r\n";
  h += "\r\n";
  send_all(fd, h.data(), h.size());
  if (req.method == "HEAD") return;
  if (res.stream_csv)
    web_stream_csv(*env.store, [](void* ctx, const char* d, size_t len) { send_all(*(int*)ctx, d, len); }, &fd);
  else
    send_all(fd, res.body.data(), res.body.size());
  if (req.method != "GET" || res.status >= 400) printf("[http] %s %s -> %d\n", req.method.c_str(), req.path.c_str(), res.status);
}

void sim_http_poll(WebEnv (*make_env)()) {
  if (g_listen < 0) return;
  for (int i = 0; i < 8; i++) {
    int fd = accept(g_listen, nullptr, nullptr);
    if (fd < 0) return;
    int flags = fcntl(fd, F_GETFL);
    fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);   // accepted sockets may inherit non-blocking
    serve(fd, make_env());
    close(fd);
  }
}
