// Package seed derives per-user problem instances. It is a bit-for-bit port of
// engine-cpp/src/params.{h,cpp}; the golden vectors in seed_test.go are shared
// with engine-cpp/tests/test_params.cpp.
package seed

import (
	"bytes"
	"crypto/hmac"
	"crypto/sha256"
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"math/big"
	"sort"
	"strconv"
)

const (
	absMax   = int64(1_000_000_000_000_000_000)
	maxDraws = 100000
)

// Derive returns HMAC-SHA256(key, "halmos:v1:<user>:<problem>:<version>").
func Derive(key []byte, userID, problemID int64, version int) []byte {
	m := hmac.New(sha256.New, key)
	fmt.Fprintf(m, "halmos:v1:%d:%d:%d", userID, problemID, version)
	return m.Sum(nil)
}

type spec struct {
	name    string
	prime   bool
	lo, hi  int64
	coprime string
}

type rawSpec struct {
	Type        string       `json:"type"`
	Min         *json.Number `json:"min"`
	Max         *json.Number `json:"max"`
	CoprimeWith *string      `json:"coprime_with"`
}

// Expand turns a param_schema and a 32-byte seed into the canonical params
// JSON object (keys sorted), e.g. {"a":49,"c":63,"p":34673}.
func Expand(schema []byte, seed []byte) (string, error) {
	if len(seed) != 32 {
		return "", errors.New("seed must be 32 bytes")
	}
	var raw map[string]json.RawMessage
	if err := json.Unmarshal(schema, &raw); err != nil || raw == nil {
		return "", errors.New("param_schema must be a JSON object")
	}
	specs := make([]spec, 0, len(raw))
	for name, msg := range raw {
		if name == "" || len(name) > 32 {
			return "", errors.New("bad parameter name")
		}
		var r rawSpec
		dec := json.NewDecoder(bytes.NewReader(msg))
		dec.UseNumber()
		if err := dec.Decode(&r); err != nil {
			return "", fmt.Errorf("parameter %q: must be an object", name)
		}
		s := spec{name: name}
		if r.Type != "int" && r.Type != "prime" {
			return "", fmt.Errorf("parameter %q: type must be \"int\" or \"prime\"", name)
		}
		s.prime = r.Type == "prime"
		if r.Min == nil || r.Max == nil {
			return "", fmt.Errorf("parameter %q: min and max must be integers", name)
		}
		var err1, err2 error
		s.lo, err1 = strconv.ParseInt(r.Min.String(), 10, 64)
		s.hi, err2 = strconv.ParseInt(r.Max.String(), 10, 64)
		if err1 != nil || err2 != nil {
			return "", fmt.Errorf("parameter %q: min and max must be integers", name)
		}
		if s.lo > s.hi {
			return "", fmt.Errorf("parameter %q: min > max", name)
		}
		if s.lo < -absMax || s.hi > absMax {
			return "", fmt.Errorf("parameter %q: bounds exceed 1e18", name)
		}
		if r.CoprimeWith != nil {
			s.coprime = *r.CoprimeWith
		}
		specs = append(specs, s)
	}
	for _, s := range specs {
		if s.coprime == "" {
			continue
		}
		found := false
		for _, o := range specs {
			if o.name == s.coprime {
				found = true
				if o.coprime != "" {
					return "", fmt.Errorf(
						"parameter %q: coprime_with target must be independent",
						s.name,
					)
				}
			}
		}
		if !found {
			return "", fmt.Errorf(
				"parameter %q: coprime_with references unknown %q",
				s.name,
				s.coprime,
			)
		}
	}
	sort.Slice(specs, func(i, j int) bool {
		di, dj := specs[i].coprime != "", specs[j].coprime != ""
		if di != dj {
			return !di
		}
		return specs[i].name < specs[j].name
	})
	done := make(map[string]int64, len(specs))
	for _, s := range specs {
		v, err := gen(seed, s, done)
		if err != nil {
			return "", err
		}
		done[s.name] = v
	}
	out, err := json.Marshal(done) // encoding/json sorts map keys
	return string(out), err
}

func draw(seed []byte, name string, k uint64) uint64 {
	m := hmac.New(sha256.New, seed)
	m.Write([]byte(name + ":" + strconv.FormatUint(k, 10)))
	return binary.BigEndian.Uint64(m.Sum(nil)[:8])
}

func gen(seed []byte, s spec, done map[string]int64) (int64, error) {
	span := uint64(s.hi-s.lo) + 1
	limit := -((-span) % span) // 2^64 - (2^64 mod span); 0 means every draw is accepted
	other := done[s.coprime]
	for k := uint64(0); k < maxDraws; k++ {
		u := draw(seed, s.name, k)
		if limit != 0 && u >= limit {
			continue
		}
		v := s.lo + int64(u%span)
		if s.prime && (v < 2 || !big.NewInt(v).ProbablyPrime(0)) {
			continue
		}
		if s.coprime != "" && gcd(abs(v), abs(other)) != 1 {
			continue
		}
		return v, nil
	}
	return 0, fmt.Errorf("parameter %q: no admissible value found in range", s.name)
}

func abs(v int64) uint64 {
	if v < 0 {
		return uint64(-v)
	}
	return uint64(v)
}

func gcd(a, b uint64) uint64 {
	for b != 0 {
		a, b = b, a%b
	}
	return a
}
