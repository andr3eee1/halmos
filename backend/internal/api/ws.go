package api

import (
	"context"
	"encoding/json"
	"net/http"
	"time"

	"github.com/coder/websocket"

	"github.com/andr3eee1/halmos/backend/internal/events"
)

// websocket streams events: the viewer's own verdicts, "standings" pings for
// any contest whose scoreboard changed, and rating updates. Anonymous viewers
// get the broadcasts only. The Origin must match the Host (library default).
func (s *Server) websocket(w http.ResponseWriter, r *http.Request) {
	u := currentUser(r)
	conn, err := websocket.Accept(w, r, nil)
	if err != nil {
		return
	}
	c := &events.Client{Send: make(chan []byte, 32)}
	var handle any
	if u != nil {
		c.UserID = u.ID
		handle = u.Handle
	}
	s.hub.Add(c)
	defer s.hub.Remove(c)

	ctx := conn.CloseRead(r.Context())
	write := func(msg []byte) error {
		wctx, cancel := context.WithTimeout(ctx, 10*time.Second)
		defer cancel()
		return conn.Write(wctx, websocket.MessageText, msg)
	}
	hello, _ := json.Marshal(map[string]any{"type": "hello", "user": handle})
	if write(hello) != nil {
		return
	}
	ping := time.NewTicker(30 * time.Second)
	defer ping.Stop()
	for {
		select {
		case <-ctx.Done():
			conn.Close(websocket.StatusNormalClosure, "")
			return
		case msg := <-c.Send:
			if write(msg) != nil {
				return
			}
		case <-ping.C:
			pctx, cancel := context.WithTimeout(ctx, 10*time.Second)
			err := conn.Ping(pctx)
			cancel()
			if err != nil {
				return
			}
		}
	}
}
