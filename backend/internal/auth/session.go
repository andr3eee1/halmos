package auth

import (
	"context"
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"errors"
	"time"

	"github.com/redis/go-redis/v9"
)

const CookieName = "halmos_session"

// Sessions stores opaque bearer tokens in Redis. Only an HMAC of the token is
// used as the key, so a Redis dump does not yield usable session cookies.
type Sessions struct {
	RDB    *redis.Client
	Secret []byte
	TTL    time.Duration
}

func (s *Sessions) key(token string) string {
	m := hmac.New(sha256.New, s.Secret)
	m.Write([]byte(token))
	return "halmos:sess:" + hex.EncodeToString(m.Sum(nil))
}

func (s *Sessions) Create(ctx context.Context, userID int64) (string, error) {
	b := make([]byte, 32)
	if _, err := rand.Read(b); err != nil {
		return "", err
	}
	token := base64.RawURLEncoding.EncodeToString(b)
	return token, s.RDB.Set(ctx, s.key(token), userID, s.TTL).Err()
}

// Lookup returns the user id for a token, or 0 when it is unknown or expired.
// Sessions are sliding: past half their lifetime they are extended.
func (s *Sessions) Lookup(ctx context.Context, token string) (int64, error) {
	if len(token) != 43 {
		return 0, nil
	}
	k := s.key(token)
	id, err := s.RDB.Get(ctx, k).Int64()
	if errors.Is(err, redis.Nil) {
		return 0, nil
	}
	if err != nil {
		return 0, err
	}
	if ttl, err := s.RDB.TTL(ctx, k).Result(); err == nil && ttl < s.TTL/2 {
		s.RDB.Expire(ctx, k, s.TTL)
	}
	return id, nil
}

func (s *Sessions) Delete(ctx context.Context, token string) error {
	if len(token) != 43 {
		return nil
	}
	return s.RDB.Del(ctx, s.key(token)).Err()
}
