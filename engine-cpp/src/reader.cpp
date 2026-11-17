#include "reader.h"

#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cstring>

#include "json.h"

namespace hm {

namespace {

// The output is held to this shape: a list of claims, each a role and a
// line of math without quotes, backslashes or line breaks.
const char* kGrammar = R"(root ::= "{\"claims\":[" (claim ("," claim)*)? "]}"
claim ::= "{\"role\":\"" role "\",\"math\":\"" math "\"}"
role ::= "derive" | "assume"
math ::= [^"\\\n]{1,120}
)";

const char* kSystem =
    "You translate ONE sentence of a math proof into claims written in a "
    "formal notation. Output only the claims the sentence states, in order.\n"
    "Notation: a | b (a divides b), a !| b, a equiv b (mod m), a nequiv b "
    "(mod m), <=, >=, !=, x in ZZ, x in PP (prime), x notin QQ, sqrt(x), "
    "abs(x), gcd(a, b), a^b.\n"
    "\"n is even\" is 2 | n. \"n is odd\" is 2 !| n. role is \"assume\" for "
    "an assumption (let, suppose, assume), otherwise \"derive\".\n"
    "Examples:\n"
    "Sentence: Since $n$ is even, $n^2$ is divisible by $4$.\n"
    "{\"claims\":[{\"role\":\"derive\",\"math\":\"4 | n^2\"}]}\n"
    "Sentence: So $a$ and $b$ are both even.\n"
    "{\"claims\":[{\"role\":\"derive\",\"math\":\"2 | a\"},{\"role\":"
    "\"derive\",\"math\":\"2 | b\"}]}\n"
    "Sentence: Let $x$ be the largest of $a$, $b$, $c$.\n"
    "{\"claims\":[{\"role\":\"assume\",\"math\":\"x >= a\"},{\"role\":"
    "\"assume\",\"math\":\"x >= b\"},{\"role\":\"assume\",\"math\":\"x >= "
    "c\"}]}\n"
    "Sentence: Suppose $p$ is an odd prime.\n"
    "{\"claims\":[{\"role\":\"assume\",\"math\":\"p in PP\"},{\"role\":"
    "\"assume\",\"math\":\"2 !| p\"}]}\n"
    "Sentence: Deci $n^2$ da restul $1$ la impartirea cu $4$.\n"
    "{\"claims\":[{\"role\":\"derive\",\"math\":\"n^2 equiv 1 (mod 4)\"}]}\n"
    "Previous sentence (context only, do not translate it): Let $m$ be a "
    "multiple of $3$.\n"
    "Sentence: Then its cube is a multiple of 27.\n"
    "{\"claims\":[{\"role\":\"derive\",\"math\":\"27 | m^3\"}]}\n"
    "Sentence: $m$ is even so it leaves only remainders 0, 2 and 4 when "
    "divided by 6, and so its square leaves remainder 0 or 4.\n"
    "{\"claims\":[{\"role\":\"derive\",\"math\":\"m equiv 0, 2, 4 (mod "
    "6)\"},{\"role\":\"derive\",\"math\":\"m^2 equiv 0, 4 (mod 6)\"}]}\n"
    "Previous sentence (context only, do not translate it): Fie $m$ un "
    "multiplu de $3$.\n"
    "Sentence: Atunci cubul său este divizibil cu 27.\n"
    "{\"claims\":[{\"role\":\"derive\",\"math\":\"27 | m^3\"}]}\n"
    "Sentence: Fie $p$ un număr prim mai mare decât $3$.\n"
    "{\"claims\":[{\"role\":\"assume\",\"math\":\"p in PP\"},{\"role\":"
    "\"assume\",\"math\":\"p > 3\"}]}\n"
    "Sentence: Rezultă că $a$ și $b$ sunt ambele pare, deci nu sunt prime "
    "între ele.\n"
    "{\"claims\":[{\"role\":\"derive\",\"math\":\"2 | a\"},{\"role\":"
    "\"derive\",\"math\":\"2 | b\"}]}\n"
    "A line can name numbers in words or without $...$: \"remainder 1\" is "
    "the number 1. \"Leaves remainder r when divided by d\" is "
    "x equiv r (mod d), never a divisibility.\n"
    "Sentences may be in Romanian: par/pară = even, impar = odd, prim = "
    "prime, divizibil cu = divisible by, divide = divides, restul = the "
    "remainder, la împărțirea cu d / când îl împărțim la d = when divided "
    "by d, pătratul său / pătratul lui x / x la pătrat = x^2 (its square: x "
    "is the number the sentence is about), cubul său = x^3, cel puțin = at "
    "least, cel mult = at most, mai mare decât = greater than, mai mic decât "
    "= less than, pozitiv = positive, fie / presupunem = let / suppose "
    "(assume), deci / rezultă / avem = so (derive).";

// http://host:port -> host, port.
bool split_url(const std::string& url, std::string& host, std::string& port) {
  const std::string scheme = "http://";
  if (url.compare(0, scheme.size(), scheme) != 0) {
    return false;
  }
  std::string rest = url.substr(scheme.size());
  size_t slash = rest.find('/');
  if (slash != std::string::npos) {
    rest = rest.substr(0, slash);
  }
  size_t colon = rest.rfind(':');
  host = colon == std::string::npos ? rest : rest.substr(0, colon);
  port = colon == std::string::npos ? "80" : rest.substr(colon + 1);
  return !host.empty() && !port.empty();
}

// POST body to host:port/path; the response body, or "" on any failure.
std::string http_post(const std::string& host, const std::string& port,
                      const std::string& path, const std::string& body,
                      int timeout_ms) {
  addrinfo hints;
  memset(&hints, 0, sizeof hints);
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* res = nullptr;
  if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
    return "";
  }
  int fd = -1;
  for (addrinfo* a = res; a && fd < 0; a = a->ai_next) {
    fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if (fd < 0) {
      continue;
    }
    timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (connect(fd, a->ai_addr, a->ai_addrlen) != 0) {
      close(fd);
      fd = -1;
    }
  }
  freeaddrinfo(res);
  if (fd < 0) {
    return "";
  }
  std::string req = "POST " + path + " HTTP/1.1\r\nHost: " + host +
                    "\r\nContent-Type: application/json\r\nContent-Length: " +
                    std::to_string(body.size()) +
                    "\r\nConnection: close\r\n\r\n" + body;
  size_t sent = 0;
  while (sent < req.size()) {
    ssize_t n = send(fd, req.data() + sent, req.size() - sent, 0);
    if (n <= 0) {
      close(fd);
      return "";
    }
    sent += (size_t)n;
  }
  std::string resp;
  char buf[4096];
  for (;;) {
    ssize_t n = recv(fd, buf, sizeof buf, 0);
    if (n <= 0) {
      break;
    }
    resp.append(buf, (size_t)n);
    if (resp.size() > (1 << 20)) {
      break;  // far more than any translation
    }
  }
  close(fd);
  size_t sp = resp.find(' ');
  size_t head = resp.find("\r\n\r\n");
  if (sp == std::string::npos || head == std::string::npos ||
      resp.compare(sp + 1, 3, "200") != 0) {
    return "";
  }
  std::string headers = resp.substr(0, head);
  std::string out = resp.substr(head + 4);
  for (auto& c : headers) {
    c = (char)tolower((unsigned char)c);
  }
  if (headers.find("transfer-encoding: chunked") != std::string::npos) {
    std::string joined;
    size_t at = 0;
    while (at < out.size()) {
      size_t eol = out.find("\r\n", at);
      if (eol == std::string::npos) {
        break;
      }
      size_t len = strtoul(out.substr(at, eol - at).c_str(), nullptr, 16);
      if (len == 0) {
        break;
      }
      joined += out.substr(eol + 2, len);
      at = eol + 2 + len + 2;
    }
    out = joined;
  }
  return out;
}

}  // namespace

// "previous\nsentence": the previous line is context; only the last line
// is translated.
std::string reader_prompt(const std::string& sentence, int variant) {
  size_t nl = sentence.rfind('\n');
  std::string user =
      nl == std::string::npos
          ? "Sentence: " + sentence
          : "Previous sentence (context only, do not translate it): " +
                sentence.substr(0, nl) +
                "\nSentence: " + sentence.substr(nl + 1);
  // The second reading words the task differently, so that a misreading
  // of the first is unlikely to repeat.
  std::string system =
      variant == 0
          ? std::string(kSystem)
          : std::string(
                "Rewrite the statement made by the LAST sentence below as "
                "formulas, exactly as the student wrote it, even if it is "
                "false. Do not correct the student.\n") +
                kSystem;
  return std::string("<|im_start|>system\n") + system +
         "<|im_end|>\n<|im_start|>user\n" + user +
         "<|im_end|>\n<|im_start|>assistant\n";
}

std::string reader_translate(const ReaderCfg& cfg, const std::string& sentence,
                             int variant) {
  std::string host, port;
  if (cfg.url.empty() || sentence.size() > 600 ||
      !split_url(cfg.url, host, port)) {
    return "";
  }
  std::string body =
      "{\"prompt\":" + json_quote(reader_prompt(sentence, variant)) +
      ",\"grammar\":" + json_quote(kGrammar) +
      ",\"temperature\":0,\"seed\":1,\"n_predict\":200,"
      "\"cache_prompt\":true}";
  std::string resp = http_post(host, port, "/completion", body, cfg.timeout_ms);
  JVal v;
  std::string err;
  if (resp.empty() || !json_parse(resp, v, err)) {
    return "";
  }
  const JVal* content = json_get(v, "content");
  return content && content->t == J_STR ? content->s : "";
}

}  // namespace hm
