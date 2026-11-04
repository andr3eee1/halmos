// Package events fans halmosd events out to connected WebSocket clients.
package events

import "sync"

// Client is one WebSocket connection. UserID is 0 for anonymous viewers.
type Client struct {
	UserID int64
	Send   chan []byte
}

type Hub struct {
	mu      sync.Mutex
	clients map[*Client]struct{}
}

func NewHub() *Hub {
	return &Hub{clients: map[*Client]struct{}{}}
}

func (h *Hub) Add(c *Client) {
	h.mu.Lock()
	h.clients[c] = struct{}{}
	h.mu.Unlock()
}

func (h *Hub) Remove(c *Client) {
	h.mu.Lock()
	delete(h.clients, c)
	h.mu.Unlock()
}

// SendUser delivers msg to every connection of one user. Slow clients whose
// buffer is full miss the message rather than stalling the fan-out.
func (h *Hub) SendUser(userID int64, msg []byte) {
	h.mu.Lock()
	defer h.mu.Unlock()
	for c := range h.clients {
		if c.UserID == userID {
			select {
			case c.Send <- msg:
			default:
			}
		}
	}
}

func (h *Hub) Broadcast(msg []byte) {
	h.mu.Lock()
	defer h.mu.Unlock()
	for c := range h.clients {
		select {
		case c.Send <- msg:
		default:
		}
	}
}

func (h *Hub) Len() int {
	h.mu.Lock()
	defer h.mu.Unlock()
	return len(h.clients)
}
