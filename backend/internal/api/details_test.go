package api

import (
	"encoding/json"
	"testing"
)

func TestWithoutGraph(t *testing.T) {
	in := json.RawMessage(`{"engine":"proof/1","steps":[],"graph":{"claims":[]}}`)
	var got map[string]json.RawMessage
	if err := json.Unmarshal(withoutGraph(in), &got); err != nil {
		t.Fatal(err)
	}
	if _, ok := got["graph"]; ok {
		t.Error("the parse tree is still in the report")
	}
	if string(got["engine"]) != `"proof/1"` {
		t.Errorf("engine = %s, want \"proof/1\"", got["engine"])
	}
	plain := json.RawMessage(`{"engine":"answer/1"}`)
	if string(withoutGraph(plain)) != string(plain) {
		t.Error("a report without a parse tree changed")
	}
	if withoutGraph(nil) != nil {
		t.Error("no report should stay no report")
	}
}
