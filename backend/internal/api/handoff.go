package api

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"strconv"
	"strings"
	"time"

	"github.com/andr3eee1/halmos/backend/internal/handoff"
	"github.com/andr3eee1/halmos/backend/internal/photo"
)

// Phone handoff: a user writing a proof on a PC takes the photos with their
// phone. The PC opens an upload session (/photo-handoffs, signed in); the
// phone uploads with the session's bearer token (/phone-upload, no account).
// Photos wait in Redis until the PC page attaches them to the submission,
// which then goes through the ordinary multipart upload.
const (
	handoffTTL         = 15 * time.Minute
	handoffMaxAttempts = 3 * maxPhotos
	handoffPerWindow   = 10 // sessions a user may open per 10 minutes
	redeemFailures     = 10 // wrong codes an address may try per 10 minutes
	phoneUploadPath    = "/api/v1/phone-upload/photos"
)

func newHandoffStore(s *Server) *handoff.Store {
	return &handoff.Store{
		RDB:         s.rdb,
		TTL:         handoffTTL,
		MaxPhotos:   maxPhotos,
		MaxAttempts: handoffMaxAttempts,
	}
}

func handoffError(err error) error {
	switch {
	case errors.Is(err, handoff.ErrNotFound):
		return &apiError{http.StatusGone, "expired", err.Error()}
	case errors.Is(err, handoff.ErrFull):
		return errConflict(fmt.Sprintf("at most %d photos per proof", maxPhotos))
	case errors.Is(err, handoff.ErrAttempts):
		return errTooMany("too many upload attempts; start again from your computer")
	}
	return err
}

type handoffOut struct {
	ID        string         `json:"id"`
	Problem   string         `json:"problem,omitempty"`
	Contest   string         `json:"contest,omitempty"`
	ExpiresAt time.Time      `json:"expires_at"`
	MaxPhotos int            `json:"max_photos"`
	Photos    []handoff.Meta `json:"photos"`
	Token     string         `json:"token,omitempty"`
	Code      string         `json:"code,omitempty"`
}

func handoffView(sess handoff.Session) handoffOut {
	photos := sess.Photos
	if photos == nil {
		photos = []handoff.Meta{}
	}
	return handoffOut{
		ID:        sess.ID,
		Problem:   sess.Problem,
		Contest:   sess.Contest,
		ExpiresAt: sess.ExpiresAt,
		MaxPhotos: maxPhotos,
		Photos:    photos,
	}
}

// publishHandoff tells the owner's open pages about their session, through
// the same pub/sub channel as verdicts so every API instance relays it.
func (s *Server) publishHandoff(ctx context.Context, userID int64, id, action string, extra map[string]any) {
	msg := map[string]any{"type": "handoff", "user_id": userID, "handoff": id, "action": action}
	for k, v := range extra {
		msg[k] = v
	}
	b, _ := json.Marshal(msg)
	if err := s.rdb.Publish(ctx, s.cfg.EventsChannel, b).Err(); err != nil {
		s.log.Error("publish handoff event", "err", err)
	}
}

func (s *Server) windowLimit(ctx context.Context, key string, max int64) (bool, error) {
	k := fmt.Sprintf("halmos:rl:%s:%d", key, time.Now().Unix()/600)
	n, err := s.rdb.Incr(ctx, k).Result()
	if err != nil {
		return false, err
	}
	if n == 1 {
		s.rdb.Expire(ctx, k, 20*time.Minute)
	}
	return n <= max, nil
}

// clientIP is the address nginx saw; it overwrites X-Real-IP at the edge.
func clientIP(r *http.Request) string {
	if ip := r.Header.Get("X-Real-IP"); ip != "" {
		return ip
	}
	host, _, err := net.SplitHostPort(r.RemoteAddr)
	if err != nil {
		return r.RemoteAddr
	}
	return host
}

// ------------------------------------------------------------- the PC side

// createHandoff opens an upload session for one proof problem.
func (s *Server) createHandoff(w http.ResponseWriter, r *http.Request) error {
	u, err := requireUser(r)
	if err != nil {
		return err
	}
	var body struct {
		Problem string `json:"problem"`
		Contest string `json:"contest"`
	}
	if err := decode(r, &body); err != nil {
		return err
	}
	ctx := r.Context()
	p, err := s.loadProblem(ctx, body.Problem)
	if err != nil {
		return err
	}
	if !p.visibleTo(u) {
		return errNotFound("no such problem")
	}
	if p.Kind != "proof" {
		return errBadRequest("photos can only be attached to proof submissions")
	}
	ok, err := s.windowLimit(ctx, fmt.Sprintf("handoff:%d", u.ID), handoffPerWindow)
	if err != nil {
		return err
	}
	if !ok {
		return errTooMany("too many phone upload links; wait a few minutes")
	}
	c, replaced, err := s.handoff.Create(ctx, u.ID, body.Problem, body.Contest)
	if err != nil {
		return err
	}
	if replaced != "" {
		s.publishHandoff(ctx, u.ID, replaced, "closed", nil)
	}
	out := handoffView(c.Session)
	out.Token = c.Token
	out.Code = c.Code
	writeJSON(w, http.StatusCreated, map[string]any{"handoff": out})
	return nil
}

func (s *Server) getHandoff(w http.ResponseWriter, r *http.Request) error {
	u, err := requireUser(r)
	if err != nil {
		return err
	}
	sess, err := s.handoff.Owned(r.Context(), r.PathValue("id"), u.ID)
	if err != nil {
		return handoffError(err)
	}
	writeJSON(w, http.StatusOK, map[string]any{"handoff": handoffView(sess)})
	return nil
}

// getHandoffPhoto serves a waiting photo to the PC page that will attach it.
func (s *Server) getHandoffPhoto(w http.ResponseWriter, r *http.Request) error {
	u, err := requireUser(r)
	if err != nil {
		return err
	}
	ctx := r.Context()
	sess, err := s.handoff.Owned(ctx, r.PathValue("id"), u.ID)
	if err != nil {
		return handoffError(err)
	}
	ordinal, err := strconv.Atoi(r.PathValue("ordinal"))
	if err != nil {
		return errNotFound("no such photo")
	}
	m, data, err := s.handoff.Photo(ctx, sess, ordinal)
	if errors.Is(err, handoff.ErrNotFound) {
		return errNotFound("no such photo")
	}
	if err != nil {
		return err
	}
	w.Header().Set("Content-Type", m.ContentType)
	w.Header().Set("Cache-Control", "private, no-store")
	w.Header().Set("Content-Length", strconv.Itoa(len(data)))
	w.WriteHeader(http.StatusOK)
	w.Write(data)
	return nil
}

// deleteHandoff revokes a session: the PC page closed or the proof was sent.
func (s *Server) deleteHandoff(w http.ResponseWriter, r *http.Request) error {
	u, err := requireUser(r)
	if err != nil {
		return err
	}
	id := r.PathValue("id")
	err = s.handoff.Revoke(r.Context(), id, u.ID)
	if err != nil && !errors.Is(err, handoff.ErrNotFound) {
		return err
	}
	if err == nil {
		s.publishHandoff(r.Context(), u.ID, id, "closed", nil)
	}
	w.WriteHeader(http.StatusNoContent)
	return nil
}

// ---------------------------------------------------------- the phone side

// phoneSession authorizes a phone request by its bearer token alone. Session
// cookies are ignored: the phone needs no account and gets no access to one.
func (s *Server) phoneSession(r *http.Request) (handoff.Session, error) {
	auth := r.Header.Get("Authorization")
	token, ok := strings.CutPrefix(auth, "Bearer ")
	if !ok {
		return handoff.Session{}, handoffError(handoff.ErrNotFound)
	}
	sess, err := s.handoff.ByToken(r.Context(), strings.TrimSpace(token))
	if err != nil {
		return handoff.Session{}, handoffError(err)
	}
	return sess, nil
}

// phoneView is all the phone learns: how many photos, how long it has.
func phoneView(sess handoff.Session) map[string]any {
	return map[string]any{
		"expires_at": sess.ExpiresAt,
		"photos":     len(sess.Photos),
		"max_photos": maxPhotos,
	}
}

func (s *Server) phoneStatus(w http.ResponseWriter, r *http.Request) error {
	sess, err := s.phoneSession(r)
	if err != nil {
		return err
	}
	s.publishHandoff(r.Context(), sess.UserID, sess.ID, "connected", nil)
	writeJSON(w, http.StatusOK, map[string]any{"upload": phoneView(sess)})
	return nil
}

// phoneRedeem trades the short code typed on the phone for a token. Wrong
// codes are limited per address, on top of nginx's request limit.
func (s *Server) phoneRedeem(w http.ResponseWriter, r *http.Request) error {
	var body struct {
		Code string `json:"code"`
	}
	if err := decode(r, &body); err != nil {
		return err
	}
	ctx := r.Context()
	key := "redeem:" + clientIP(r)
	failures, err := s.rdb.Get(ctx, fmt.Sprintf("halmos:rl:%s:%d", key, time.Now().Unix()/600)).Int64()
	if err == nil && failures >= redeemFailures {
		return errTooMany("too many wrong codes; wait a few minutes")
	}
	token, sess, err := s.handoff.Redeem(ctx, body.Code)
	if errors.Is(err, handoff.ErrNotFound) {
		if _, err := s.windowLimit(ctx, key, redeemFailures); err != nil {
			return err
		}
		return &apiError{http.StatusNotFound, "not_found", "that code is wrong or has expired"}
	}
	if err != nil {
		return err
	}
	s.publishHandoff(ctx, sess.UserID, sess.ID, "connected", nil)
	writeJSON(w, http.StatusOK, map[string]any{"token": token, "upload": phoneView(sess)})
	return nil
}

// phoneUpload takes one photo as the raw request body, validated and
// re-encoded exactly like a photo attached on the PC.
func (s *Server) phoneUpload(w http.ResponseWriter, r *http.Request) error {
	sess, err := s.phoneSession(r)
	if err != nil {
		return err
	}
	ctx := r.Context()
	if err := s.handoff.Attempt(ctx, sess); err != nil {
		return handoffError(err)
	}
	raw, err := io.ReadAll(io.LimitReader(r.Body, maxPhotoBytes+1))
	if err != nil {
		return err
	}
	if len(raw) > maxPhotoBytes {
		return errBadRequest("the photo is larger than %d MB", maxPhotoBytes>>20)
	}
	res, err := photo.Process(raw)
	if errors.Is(err, photo.ErrUnsupported) || errors.Is(err, photo.ErrTooLarge) {
		return errBadRequest("%v", err)
	}
	if err != nil {
		return err
	}
	m, err := s.handoff.AddPhoto(ctx, sess, res.ContentType, res.Width, res.Height, res.Data)
	if err != nil {
		return handoffError(err)
	}
	s.publishHandoff(ctx, sess.UserID, sess.ID, "photo", map[string]any{"photo": m})
	writeJSON(w, http.StatusCreated, map[string]any{
		"photo":  map[string]any{"ordinal": m.Ordinal},
		"upload": phoneView(handoff.Session{ExpiresAt: sess.ExpiresAt, Photos: make([]handoff.Meta, m.Ordinal)}),
	})
	return nil
}
