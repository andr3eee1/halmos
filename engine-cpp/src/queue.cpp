#include "queue.h"

#include <cstdlib>
#include <cstring>
#include <vector>

namespace hm {

static int hexv(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  return -1;
}

static std::string pct_decode(const std::string& s) {
  std::string o;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '%' && i + 2 < s.size() && hexv(s[i + 1]) >= 0 &&
        hexv(s[i + 2]) >= 0) {
      o += (char)(hexv(s[i + 1]) << 4 | hexv(s[i + 2]));
      i += 2;
    } else {
      o += s[i];
    }
  }
  return o;
}

bool redis_url_parse(const std::string& url, RedisUrl& out, std::string& err) {
  out = RedisUrl();
  const std::string pre = "redis://";
  if (url.compare(0, pre.size(), pre) != 0) {
    err = "REDIS_URL must start with redis://";
    return false;
  }
  std::string rest = url.substr(pre.size());
  size_t slash = rest.find('/');
  std::string auth_host = rest.substr(0, slash);
  if (slash != std::string::npos) {
    std::string db = rest.substr(slash + 1);
    if (!db.empty()) {
      char* end = nullptr;
      long v = strtol(db.c_str(), &end, 10);
      if (*end || v < 0 || v > 15) {
        err = "bad database index in REDIS_URL";
        return false;
      }
      out.db = (int)v;
    }
  }
  size_t at = auth_host.rfind('@');
  std::string hostport = auth_host;
  if (at != std::string::npos) {
    std::string ui = auth_host.substr(0, at);
    hostport = auth_host.substr(at + 1);
    size_t colon = ui.find(':');
    if (colon == std::string::npos) {
      out.user = pct_decode(ui);
    } else {
      out.user = pct_decode(ui.substr(0, colon));
      out.password = pct_decode(ui.substr(colon + 1));
    }
  }
  size_t colon = hostport.rfind(':');
  if (colon != std::string::npos) {
    char* end = nullptr;
    long p = strtol(hostport.c_str() + colon + 1, &end, 10);
    if (*end || p < 1 || p > 65535) {
      err = "bad port in REDIS_URL";
      return false;
    }
    out.port = (int)p;
    hostport = hostport.substr(0, colon);
  }
  if (!hostport.empty()) {
    out.host = hostport;
  }
  return true;
}

struct Reply {
  redisReply* r = nullptr;

  ~Reply() {
    if (r) {
      freeReplyObject(r);
    }
  }
};

static redisReply* cmd(Rq& q, const std::vector<std::string>& args) {
  std::vector<const char*> av;
  std::vector<size_t> al;
  for (auto& a : args) {
    av.push_back(a.data());
    al.push_back(a.size());
  }
  return (redisReply*)redisCommandArgv(q.c, (int)av.size(), av.data(),
                                       al.data());
}

static std::string rerr(Rq& q, redisReply* r) {
  if (r && r->type == REDIS_REPLY_ERROR) {
    return std::string(r->str, r->len);
  }
  if (q.c && q.c->err) {
    return q.c->errstr;
  }
  return "no reply from redis";
}

static bool broken(Rq& q) {
  return !q.c || q.c->err;
}

bool rq_connect(Rq& q, const std::string& url, std::string& err) {
  rq_close(q);
  q.url = url;
  RedisUrl u;
  if (!redis_url_parse(url, u, err)) {
    return false;
  }
  timeval tv{3, 0};
  q.c = redisConnectWithTimeout(u.host.c_str(), u.port, tv);
  if (!q.c || q.c->err) {
    err = q.c ? q.c->errstr : "cannot allocate redis context";
    rq_close(q);
    return false;
  }
  if (!u.password.empty()) {
    Reply r;
    r.r = u.user.empty() ? cmd(q, {"AUTH", u.password})
                         : cmd(q, {"AUTH", u.user, u.password});
    if (!r.r || r.r->type == REDIS_REPLY_ERROR) {
      err = "redis AUTH failed: " + rerr(q, r.r);
      rq_close(q);
      return false;
    }
  }
  if (u.db) {
    Reply r;
    r.r = cmd(q, {"SELECT", std::to_string(u.db)});
    if (!r.r || r.r->type == REDIS_REPLY_ERROR) {
      err = "redis SELECT failed: " + rerr(q, r.r);
      rq_close(q);
      return false;
    }
  }
  return true;
}

void rq_close(Rq& q) {
  if (q.c) {
    redisFree(q.c);
  }
  q.c = nullptr;
}

bool rq_ensure(Rq& q, std::string& err) {
  if (!broken(q)) {
    return true;
  }
  return rq_connect(q, q.url, err);
}

int rq_blmove(Rq& q, const std::string& src, const std::string& dst,
              int timeout_s, std::string& item, std::string& err) {
  timeval tv{timeout_s + 5, 0};
  redisSetTimeout(q.c, tv);
  Reply r;
  r.r =
      cmd(q, {"BLMOVE", src, dst, "RIGHT", "LEFT", std::to_string(timeout_s)});
  if (!r.r || r.r->type == REDIS_REPLY_ERROR) {
    err = rerr(q, r.r);
    return -1;
  }
  if (r.r->type == REDIS_REPLY_NIL) {
    return 0;
  }
  if (r.r->type != REDIS_REPLY_STRING) {
    err = "unexpected BLMOVE reply";
    return -1;
  }
  item.assign(r.r->str, r.r->len);
  return 1;
}

static bool simple(Rq& q, const std::vector<std::string>& args,
                   std::string& err) {
  Reply r;
  r.r = cmd(q, args);
  if (!r.r || r.r->type == REDIS_REPLY_ERROR) {
    err = rerr(q, r.r);
    return false;
  }
  return true;
}

bool rq_lpush(Rq& q, const std::string& key, const std::string& val,
              std::string& err) {
  return simple(q, {"LPUSH", key, val}, err);
}

bool rq_lrem(Rq& q, const std::string& key, const std::string& val,
             std::string& err) {
  return simple(q, {"LREM", key, "1", val}, err);
}

bool rq_expire(Rq& q, const std::string& key, int seconds, std::string& err) {
  return simple(q, {"EXPIRE", key, std::to_string(seconds)}, err);
}

bool rq_publish(Rq& q, const std::string& ch, const std::string& msg,
                std::string& err) {
  return simple(q, {"PUBLISH", ch, msg}, err);
}

long rq_drain(Rq& q, const std::string& src, const std::string& dst,
              std::string& err) {
  long n = 0;
  for (;;) {
    Reply r;
    r.r = cmd(q, {"LMOVE", src, dst, "LEFT", "RIGHT"});
    if (!r.r || r.r->type == REDIS_REPLY_ERROR) {
      err = rerr(q, r.r);
      return -1;
    }
    if (r.r->type == REDIS_REPLY_NIL) {
      return n;
    }
    n++;
  }
}

bool rq_ping(Rq& q, std::string& err) {
  Reply r;
  r.r = cmd(q, {"PING"});
  if (!r.r || r.r->type != REDIS_REPLY_STATUS || strcmp(r.r->str, "PONG")) {
    err = rerr(q, r.r);
    return false;
  }
  return true;
}

}  // namespace hm
