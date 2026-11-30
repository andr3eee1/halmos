// Redis access for halmosd (hiredis). Reliable queue pattern: jobs move
// atomically from the queue list to a processing list and are removed only
// after the result is persisted.
#pragma once
#include <hiredis/hiredis.h>

#include <string>

namespace hm {

struct Rq {
  redisContext* c = nullptr;
  std::string url;
};

struct RedisUrl {
  std::string host = "127.0.0.1", user, password;
  int port = 6379, db = 0;
};

bool redis_url_parse(const std::string& url, RedisUrl& out, std::string& err);
bool rq_connect(Rq& r, const std::string& url, std::string& err);
void rq_close(Rq& r);
bool rq_ensure(Rq& r, std::string& err);
// 1 = moved an item into `item`, 0 = timed out, -1 = error.
int rq_blmove(Rq& r, const std::string& src, const std::string& dst,
              int timeout_s, std::string& item, std::string& err);
bool rq_lpush(Rq& r, const std::string& key, const std::string& val,
              std::string& err);
bool rq_lrem(Rq& r, const std::string& key, const std::string& val,
             std::string& err);
// Moves every element of src to the consuming end of dst (they run next);
// returns the count or -1.
long rq_drain(Rq& r, const std::string& src, const std::string& dst,
              std::string& err);
bool rq_expire(Rq& r, const std::string& key, int seconds, std::string& err);
bool rq_publish(Rq& r, const std::string& channel, const std::string& msg,
                std::string& err);
bool rq_ping(Rq& r, std::string& err);

}  // namespace hm
