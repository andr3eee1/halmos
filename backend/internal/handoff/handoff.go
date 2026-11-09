// Package handoff lets a signed-in user take proof photos with their phone.
//
// The PC page opens a short-lived upload session and shows its link as a QR
// code. The link carries a random bearer token; the phone presents it to
// upload photos and can do nothing else: the token is not a login, reaches no
// account data, and dies with the session. A short code is an alternative to
// scanning: it is redeemed once for a token of its own.
//
// Everything lives in Redis under one absolute expiry, so an abandoned
// session cleans itself up. Only hashes of tokens are stored.
package handoff

import (
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"strconv"
	"strings"
	"time"

	"github.com/redis/go-redis/v9"
)

const prefix = "halmos:handoff:"

// codeAlphabet leaves out look-alikes (0/O, 1/I/L) so a typed code is easy.
const codeAlphabet = "ABCDEFGHJKMNPQRSTUVWXYZ23456789"

// CodeLen characters of codeAlphabet give about 40 bits; with the redeem
// rate limit and the short lifetime that is far beyond guessing range.
const CodeLen = 8

var (
	// ErrNotFound covers unknown, expired and revoked sessions alike, so a
	// caller learns nothing about which it was.
	ErrNotFound = errors.New("this upload link is invalid or has expired")
	// ErrFull means the session already holds its maximum of photos.
	ErrFull = errors.New("this upload session is full")
	// ErrAttempts means too many uploads were tried, valid or not.
	ErrAttempts = errors.New("too many upload attempts")
)

// Store keeps upload sessions in Redis.
type Store struct {
	RDB         *redis.Client
	TTL         time.Duration // lifetime of a session, fixed at creation
	MaxPhotos   int           // photos one session may hold
	MaxAttempts int           // uploads one session may try, failed ones included
	Now         func() time.Time
}

// Session is what the owner (and, minus nothing secret, the phone) sees.
type Session struct {
	ID        string
	UserID    int64
	Problem   string
	Contest   string
	ExpiresAt time.Time
	Photos    []Meta
}

// Meta describes one stored photo.
type Meta struct {
	Ordinal     int    `json:"ordinal"`
	ContentType string `json:"content_type"`
	Width       int    `json:"width"`
	Height      int    `json:"height"`
	ByteSize    int    `json:"byte_size"`
}

func (s *Store) now() time.Time {
	if s.Now != nil {
		return s.Now()
	}
	return time.Now()
}

func sessionKey(id string) string {
	return prefix + "h:" + id
}

func tokenKey(hash string) string {
	return prefix + "t:" + hash
}

func codeKey(code string) string {
	return prefix + "c:" + code
}

func photoKey(id string, ordinal int) string {
	return fmt.Sprintf("%sp:%s:%d", prefix, id, ordinal)
}

func userKey(userID int64) string {
	return fmt.Sprintf("%su:%d", prefix, userID)
}

func hashToken(token string) string {
	sum := sha256.Sum256([]byte(token))
	return hex.EncodeToString(sum[:])
}

func randomBytes(n int) ([]byte, error) {
	b := make([]byte, n)
	_, err := rand.Read(b)
	return b, err
}

func newToken() (string, error) {
	b, err := randomBytes(32)
	if err != nil {
		return "", err
	}
	return base64.RawURLEncoding.EncodeToString(b), nil
}

func newCode() (string, error) {
	b, err := randomBytes(CodeLen)
	if err != nil {
		return "", err
	}
	out := make([]byte, CodeLen)
	for i, v := range b {
		// 256 % 31 leaves a slight bias towards the first letters; it costs
		// a fraction of a bit and does not matter at this lifetime.
		out[i] = codeAlphabet[int(v)%len(codeAlphabet)]
	}
	return string(out), nil
}

// NormalizeCode uppercases a typed code and drops spaces and dashes.
func NormalizeCode(code string) string {
	var b strings.Builder
	for _, r := range strings.ToUpper(code) {
		if r != ' ' && r != '-' {
			b.WriteRune(r)
		}
	}
	return b.String()
}

// Created is a new session with its secrets, shown once to the owner.
type Created struct {
	Session
	Token string
	Code  string
}

// Create opens a session for userID and problem, revoking the user's
// previous session: one user has at most one live upload link. It returns
// the replaced session's id ("" if none) so the caller can tell its page.
func (s *Store) Create(ctx context.Context, userID int64, problem, contest string) (Created, string, error) {
	idBytes, err := randomBytes(16)
	if err != nil {
		return Created{}, "", err
	}
	token, err := newToken()
	if err != nil {
		return Created{}, "", err
	}
	code, err := newCode()
	if err != nil {
		return Created{}, "", err
	}
	id := hex.EncodeToString(idBytes)
	exp := s.now().Add(s.TTL).Truncate(time.Second)

	previous, err := s.RDB.Get(ctx, userKey(userID)).Result()
	if err != nil && !errors.Is(err, redis.Nil) {
		return Created{}, "", err
	}
	if previous != "" {
		if err := s.revoke(ctx, previous); err != nil {
			return Created{}, "", err
		}
	}

	pipe := s.RDB.TxPipeline()
	pipe.HSet(ctx, sessionKey(id), map[string]any{
		"user":    userID,
		"problem": problem,
		"contest": contest,
		"exp":     exp.Unix(),
		"n":       0,
		"tries":   0,
		"tokens":  hashToken(token),
		"code":    code,
	})
	pipe.Set(ctx, tokenKey(hashToken(token)), id, 0)
	pipe.Set(ctx, codeKey(code), id, 0)
	pipe.Set(ctx, userKey(userID), id, 0)
	for _, k := range []string{sessionKey(id), tokenKey(hashToken(token)), codeKey(code), userKey(userID)} {
		pipe.ExpireAt(ctx, k, exp)
	}
	if _, err := pipe.Exec(ctx); err != nil {
		return Created{}, "", err
	}
	sess := Session{ID: id, UserID: userID, Problem: problem, Contest: contest, ExpiresAt: exp}
	return Created{Session: sess, Token: token, Code: code}, previous, nil
}

// load reads a session; a missing or lapsed one is ErrNotFound.
func (s *Store) load(ctx context.Context, id string) (Session, error) {
	if id == "" {
		return Session{}, ErrNotFound
	}
	h, err := s.RDB.HGetAll(ctx, sessionKey(id)).Result()
	if err != nil {
		return Session{}, err
	}
	if len(h) == 0 {
		return Session{}, ErrNotFound
	}
	userID, _ := strconv.ParseInt(h["user"], 10, 64)
	expUnix, _ := strconv.ParseInt(h["exp"], 10, 64)
	exp := time.Unix(expUnix, 0)
	// Redis expires the keys too; this guards the moment in between.
	if !s.now().Before(exp) {
		return Session{}, ErrNotFound
	}
	n, _ := strconv.Atoi(h["n"])
	sess := Session{
		ID:        id,
		UserID:    userID,
		Problem:   h["problem"],
		Contest:   h["contest"],
		ExpiresAt: exp,
		Photos:    make([]Meta, 0, n),
	}
	for i := 1; i <= n; i++ {
		var m Meta
		if json.Unmarshal([]byte(h["m"+strconv.Itoa(i)]), &m) == nil {
			m.Ordinal = i
			sess.Photos = append(sess.Photos, m)
		}
	}
	return sess, nil
}

// Owned returns session id if it belongs to userID; anyone else gets
// ErrNotFound, never a hint that it exists.
func (s *Store) Owned(ctx context.Context, id string, userID int64) (Session, error) {
	sess, err := s.load(ctx, id)
	if err != nil {
		return Session{}, err
	}
	if sess.UserID != userID {
		return Session{}, ErrNotFound
	}
	return sess, nil
}

// ByToken resolves a phone's bearer token to its session.
func (s *Store) ByToken(ctx context.Context, token string) (Session, error) {
	if token == "" || len(token) > 128 {
		return Session{}, ErrNotFound
	}
	id, err := s.RDB.Get(ctx, tokenKey(hashToken(token))).Result()
	if errors.Is(err, redis.Nil) {
		return Session{}, ErrNotFound
	}
	if err != nil {
		return Session{}, err
	}
	return s.load(ctx, id)
}

// Redeem trades a typed code for a bearer token of its own. A code works
// once: the first redeemer gets the token, any later try ErrNotFound.
func (s *Store) Redeem(ctx context.Context, code string) (string, Session, error) {
	code = NormalizeCode(code)
	if len(code) != CodeLen {
		return "", Session{}, ErrNotFound
	}
	id, err := s.RDB.GetDel(ctx, codeKey(code)).Result()
	if errors.Is(err, redis.Nil) {
		return "", Session{}, ErrNotFound
	}
	if err != nil {
		return "", Session{}, err
	}
	sess, err := s.load(ctx, id)
	if err != nil {
		return "", Session{}, err
	}
	token, err := newToken()
	if err != nil {
		return "", Session{}, err
	}
	hash := hashToken(token)
	res, err := addToken.Run(ctx, s.RDB, []string{sessionKey(id), tokenKey(hash)}, hash, id).Int()
	if err != nil {
		return "", Session{}, err
	}
	if res < 0 {
		return "", Session{}, ErrNotFound
	}
	return token, sess, nil
}

// addToken registers another token hash on a live session, with the
// session's own expiry.
var addToken = redis.NewScript(`
if redis.call('EXISTS', KEYS[1]) == 0 then
  return -1
end
local exp = tonumber(redis.call('HGET', KEYS[1], 'exp'))
local tokens = redis.call('HGET', KEYS[1], 'tokens') or ''
redis.call('HSET', KEYS[1], 'tokens', tokens .. ',' .. ARGV[1])
redis.call('SET', KEYS[2], ARGV[2])
redis.call('EXPIREAT', KEYS[2], exp)
return 1
`)

// Attempt counts one upload try against the session, before the image is
// decoded, so a phone cannot make the server chew on endless bad files.
func (s *Store) Attempt(ctx context.Context, sess Session) error {
	if len(sess.Photos) >= s.MaxPhotos {
		return ErrFull
	}
	n, err := s.RDB.HIncrBy(ctx, sessionKey(sess.ID), "tries", 1).Result()
	if err != nil {
		return err
	}
	if n > int64(s.MaxAttempts) {
		return ErrAttempts
	}
	return nil
}

// addPhoto stores a photo if the session is live and has room, atomically,
// so parallel uploads cannot exceed the limit or outlive a revocation.
var addPhoto = redis.NewScript(`
if redis.call('EXISTS', KEYS[1]) == 0 then
  return -1
end
local n = tonumber(redis.call('HGET', KEYS[1], 'n') or '0')
if n >= tonumber(ARGV[1]) then
  return -2
end
n = n + 1
local exp = tonumber(redis.call('HGET', KEYS[1], 'exp'))
local key = ARGV[2] .. n
redis.call('SET', key, ARGV[4])
redis.call('EXPIREAT', key, exp)
redis.call('HSET', KEYS[1], 'n', n, 'm' .. n, ARGV[3])
return n
`)

// AddPhoto stores an already sanitised image and returns its metadata.
func (s *Store) AddPhoto(ctx context.Context, sess Session, contentType string, width, height int, data []byte) (Meta, error) {
	m := Meta{ContentType: contentType, Width: width, Height: height, ByteSize: len(data)}
	meta, err := json.Marshal(m)
	if err != nil {
		return Meta{}, err
	}
	keyPrefix := strings.TrimSuffix(photoKey(sess.ID, 0), "0")
	n, err := addPhoto.Run(ctx, s.RDB, []string{sessionKey(sess.ID)},
		s.MaxPhotos, keyPrefix, string(meta), data).Int()
	if err != nil {
		return Meta{}, err
	}
	switch n {
	case -1:
		return Meta{}, ErrNotFound
	case -2:
		return Meta{}, ErrFull
	}
	m.Ordinal = n
	return m, nil
}

// Photo returns one stored image of a session.
func (s *Store) Photo(ctx context.Context, sess Session, ordinal int) (Meta, []byte, error) {
	for _, m := range sess.Photos {
		if m.Ordinal != ordinal {
			continue
		}
		data, err := s.RDB.Get(ctx, photoKey(sess.ID, ordinal)).Bytes()
		if errors.Is(err, redis.Nil) {
			return Meta{}, nil, ErrNotFound
		}
		return m, data, err
	}
	return Meta{}, nil, ErrNotFound
}

// Revoke ends a session of userID at once: its tokens, code and photos go.
func (s *Store) Revoke(ctx context.Context, id string, userID int64) error {
	if _, err := s.Owned(ctx, id, userID); err != nil {
		return err
	}
	return s.revoke(ctx, id)
}

func (s *Store) revoke(ctx context.Context, id string) error {
	h, err := s.RDB.HGetAll(ctx, sessionKey(id)).Result()
	if err != nil || len(h) == 0 {
		return err
	}
	keys := []string{sessionKey(id), codeKey(h["code"])}
	for _, t := range strings.Split(h["tokens"], ",") {
		if t != "" {
			keys = append(keys, tokenKey(t))
		}
	}
	n, _ := strconv.Atoi(h["n"])
	for i := 1; i <= n; i++ {
		keys = append(keys, photoKey(id, i))
	}
	if err := s.RDB.Del(ctx, keys...).Err(); err != nil {
		return err
	}
	// Only clear the user's pointer if it still points here.
	if userID, err := strconv.ParseInt(h["user"], 10, 64); err == nil {
		clearIf.Run(ctx, s.RDB, []string{userKey(userID)}, id)
	}
	return nil
}

var clearIf = redis.NewScript(`
if redis.call('GET', KEYS[1]) == ARGV[1] then
  return redis.call('DEL', KEYS[1])
end
return 0
`)
