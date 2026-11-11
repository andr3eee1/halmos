// The optional proof reader (issue #35, docs/proof-reader.md): a client for
// the judge-reader service, a small open model served by llama.cpp. It
// translates one sentence of a proof into claims in the judge's notation;
// proof_check verifies whatever comes back, so a bad translation only fails
// to help.
#pragma once
#include <string>

namespace hm {

struct ReaderCfg {
  std::string url;  // http://host:port of the llama.cpp server; "" = off
  int timeout_ms = 20000;
};

// The claims of one sentence as {"claims":[{"role":...,"math":...}]}, or ""
// (no reader, a timeout, an error). Deterministic: temperature 0, fixed
// seed, output held to that JSON by a grammar.
// variant 1 asks with a differently worded prompt, for a second reading.
std::string reader_translate(const ReaderCfg& cfg, const std::string& sentence,
                             int variant = 0);

// The prompt sent for a sentence (exposed for tests).
std::string reader_prompt(const std::string& sentence, int variant = 0);

}  // namespace hm
