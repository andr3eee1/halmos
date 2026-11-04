package seed

import (
	"encoding/hex"
	"encoding/json"
	"strings"
	"testing"
)

// Golden vectors shared with engine-cpp/tests/test_params.cpp, produced by an
// independent Python implementation of the spec.
func TestGoldenVectors(t *testing.T) {
	s := Derive([]byte("test-key"), 42, 7, 1)
	wantSeed := "93ef831f92a81821a21e496fd1717b71" + "4e3c6743150b7fe8d591fa1e3de6eb34"
	if got := hex.EncodeToString(s); got != wantSeed {
		t.Fatalf("Derive = %s", got)
	}

	schema := `{
		"a": {"type": "int", "min": 2, "max": 50},
		"p": {"type": "prime", "min": 1000, "max": 100000},
		"c": {"type": "int", "min": 1, "max": 100, "coprime_with": "p"}
	}`
	got, err := Expand([]byte(schema), s)
	if err != nil || got != `{"a":49,"c":63,"p":34673}` {
		t.Fatalf("Expand = %s, %v", got, err)
	}

	seq := make([]byte, 32)
	for i := range seq {
		seq[i] = byte(i)
	}
	cases := []struct{ schema, want string }{
		{
			`{"z": {"type": "int", "min": -1000000000000000000, "max": 1000000000000000000}}`,
			`{"z":513504634859855074}`,
		},
		{
			`{"big": {"type": "prime", "min": 100000000000000000, "max": 1000000000000000000}}`,
			`{"big":973674465453422563}`,
		},
		{`{"k": {"type": "int", "min": 5, "max": 5}}`, `{"k":5}`},
		{`{}`, `{}`},
	}
	for _, c := range cases {
		if got, err := Expand([]byte(c.schema), seq); err != nil || got != c.want {
			t.Errorf("Expand(%s) = %s, %v; want %s", c.schema, got, err, c.want)
		}
	}
}

func TestRangesAndDeterminism(t *testing.T) {
	schema := []byte(`{
		"x": {"type": "int", "min": -3, "max": 3},
		"q": {"type": "prime", "min": 2, "max": 30}
	}`)
	for u := int64(1); u <= 200; u++ {
		s := Derive([]byte("k"), u, 1, 1)
		a, err := Expand(schema, s)
		if err != nil {
			t.Fatal(err)
		}
		b, _ := Expand(schema, s)
		if a != b {
			t.Fatalf("non-deterministic: %s vs %s", a, b)
		}
		var v map[string]int64
		if err := json.Unmarshal([]byte(a), &v); err != nil {
			t.Fatal(err)
		}
		if v["x"] < -3 || v["x"] > 3 {
			t.Fatalf("x out of range: %d", v["x"])
		}
		switch v["q"] {
		case 2, 3, 5, 7, 11, 13, 17, 19, 23, 29:
		default:
			t.Fatalf("q not a prime in range: %d", v["q"])
		}
	}
}

func TestSchemaErrors(t *testing.T) {
	s := Derive([]byte("k"), 1, 1, 1)
	bad := []string{
		`[]`,
		`{"p":{"type":"prime","min":24,"max":28}}`,
		`{"a":{"type":"float","min":1,"max":2}}`,
		`{"a":{"type":"int","min":3,"max":2}}`,
		`{"a":{"type":"int","min":1.5,"max":2}}`,
		`{"a":{"type":"int","min":1,"max":2000000000000000000}}`,
		`{"a":{"type":"int","min":1,"max":9,"coprime_with":"zz"}}`,
		`{
			"a": {"type": "int", "min": 1, "max": 9, "coprime_with": "b"},
			"b": {"type": "int", "min": 1, "max": 9, "coprime_with": "a"}
		}`,
		`{"a":{"type":"int","max":9}}`,
	}
	for _, in := range bad {
		if out, err := Expand([]byte(in), s); err == nil {
			t.Errorf("Expand(%s) = %s; want error", in, out)
		}
	}
	if _, err := Expand([]byte(`{}`), []byte("short")); err == nil ||
		!strings.Contains(err.Error(), "32 bytes") {
		t.Errorf("short seed accepted: %v", err)
	}
}
