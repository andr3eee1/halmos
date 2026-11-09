package handoff

import (
	"context"
	"errors"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/alicebob/miniredis/v2"
	"github.com/redis/go-redis/v9"
)

type clock struct {
	mu  sync.Mutex
	now time.Time
}

func (c *clock) Now() time.Time {
	c.mu.Lock()
	defer c.mu.Unlock()
	return c.now
}

// newStore returns a store on a fresh in-memory Redis and a function that
// moves both the store's clock and Redis's key expiry forward.
func newStore(t *testing.T) (*Store, func(time.Duration)) {
	t.Helper()
	mr := miniredis.RunT(t)
	c := &clock{now: time.Unix(1_800_000_000, 0)}
	mr.SetTime(c.now)
	s := &Store{
		RDB:         redis.NewClient(&redis.Options{Addr: mr.Addr()}),
		TTL:         15 * time.Minute,
		MaxPhotos:   3,
		MaxAttempts: 5,
		Now:         c.Now,
	}
	advance := func(d time.Duration) {
		c.mu.Lock()
		c.now = c.now.Add(d)
		c.mu.Unlock()
		mr.SetTime(c.Now())
		mr.FastForward(d)
	}
	return s, advance
}

func create(t *testing.T, s *Store, userID int64) Created {
	t.Helper()
	c, _, err := s.Create(context.Background(), userID, "two-squares", "")
	if err != nil {
		t.Fatal(err)
	}
	return c
}

func add(t *testing.T, s *Store, sess Session) (Meta, error) {
	t.Helper()
	return s.AddPhoto(context.Background(), sess, "image/jpeg", 30, 40, []byte("jpeg bytes"))
}

func TestTokensAreRandomAndOnlyHashesAreStored(t *testing.T) {
	s, _ := newStore(t)
	a := create(t, s, 1)
	b := create(t, s, 2)
	if a.Token == b.Token || a.Code == b.Code || a.ID == b.ID {
		t.Fatal("two sessions share a secret")
	}
	if len(a.Token) < 40 {
		t.Fatalf("token %q is too short to be unguessable", a.Token)
	}
	if len(a.Code) != CodeLen || strings.Trim(a.Code, codeAlphabet) != "" {
		t.Fatalf("code %q is not %d characters of the code alphabet", a.Code, CodeLen)
	}
	keys, err := s.RDB.Keys(context.Background(), "*").Result()
	if err != nil {
		t.Fatal(err)
	}
	for _, k := range keys {
		if strings.Contains(k, a.Token) {
			t.Fatalf("the raw token is stored in key %q", k)
		}
		v, _ := s.RDB.HGetAll(context.Background(), k).Result()
		for f, x := range v {
			if strings.Contains(x, a.Token) {
				t.Fatalf("the raw token is stored in %s.%s", k, f)
			}
		}
	}
}

func TestTokenResolvesToItsSessionOnly(t *testing.T) {
	s, _ := newStore(t)
	ctx := context.Background()
	c := create(t, s, 7)
	sess, err := s.ByToken(ctx, c.Token)
	if err != nil {
		t.Fatal(err)
	}
	if sess.ID != c.ID || sess.UserID != 7 || sess.Problem != "two-squares" {
		t.Fatalf("token resolved to %+v", sess)
	}
	for _, bad := range []string{"", "nope", c.Token + "x", c.ID, c.Code, strings.Repeat("a", 500)} {
		if _, err := s.ByToken(ctx, bad); !errors.Is(err, ErrNotFound) {
			t.Errorf("ByToken(%q) = %v, want ErrNotFound", bad, err)
		}
	}
}

func TestSessionsExpire(t *testing.T) {
	s, advance := newStore(t)
	ctx := context.Background()
	c := create(t, s, 1)
	if !c.ExpiresAt.Equal(s.Now().Add(15 * time.Minute)) {
		t.Fatalf("expires at %v", c.ExpiresAt)
	}
	advance(14 * time.Minute)
	sess, err := s.ByToken(ctx, c.Token)
	if err != nil {
		t.Fatalf("token stopped working before expiry: %v", err)
	}
	if _, err := add(t, s, sess); err != nil {
		t.Fatal(err)
	}
	advance(time.Minute)
	if _, err := s.ByToken(ctx, c.Token); !errors.Is(err, ErrNotFound) {
		t.Fatalf("token works after expiry: %v", err)
	}
	if _, err := s.Owned(ctx, c.ID, 1); !errors.Is(err, ErrNotFound) {
		t.Fatalf("owner still sees the expired session: %v", err)
	}
	if _, _, err := s.Redeem(ctx, c.Code); !errors.Is(err, ErrNotFound) {
		t.Fatalf("code works after expiry: %v", err)
	}
	if _, err := add(t, s, sess); !errors.Is(err, ErrNotFound) {
		t.Fatalf("upload accepted after expiry: %v", err)
	}
	// Redis has dropped every key, photos included.
	if keys, _ := s.RDB.Keys(ctx, "*").Result(); len(keys) != 0 {
		t.Fatalf("keys outlive the session: %v", keys)
	}
}

func TestExpiryIsFixedAtCreation(t *testing.T) {
	s, advance := newStore(t)
	ctx := context.Background()
	c := create(t, s, 1)
	for range 5 {
		advance(2 * time.Minute)
		sess, err := s.ByToken(ctx, c.Token)
		if err != nil {
			t.Fatal(err)
		}
		if !sess.ExpiresAt.Equal(c.ExpiresAt) {
			t.Fatal("using the token extended the session")
		}
	}
	tok, _, err := s.Redeem(ctx, c.Code)
	if err != nil {
		t.Fatal(err)
	}
	advance(5 * time.Minute)
	if _, err := s.ByToken(ctx, tok); !errors.Is(err, ErrNotFound) {
		t.Fatalf("a redeemed token outlives its session: %v", err)
	}
}

func TestOnlyTheOwnerSeesOrRevokesASession(t *testing.T) {
	s, _ := newStore(t)
	ctx := context.Background()
	c := create(t, s, 1)
	if _, err := s.Owned(ctx, c.ID, 2); !errors.Is(err, ErrNotFound) {
		t.Fatalf("another user sees the session: %v", err)
	}
	if err := s.Revoke(ctx, c.ID, 2); !errors.Is(err, ErrNotFound) {
		t.Fatalf("another user revoked the session: %v", err)
	}
	if _, err := s.ByToken(ctx, c.Token); err != nil {
		t.Fatalf("a foreign revoke broke the session: %v", err)
	}
	if _, err := s.Owned(ctx, c.ID, 1); err != nil {
		t.Fatal(err)
	}
}

func TestRevokeEndsTokensCodeAndPhotos(t *testing.T) {
	s, _ := newStore(t)
	ctx := context.Background()
	c := create(t, s, 1)
	sess, _ := s.ByToken(ctx, c.Token)
	if _, err := add(t, s, sess); err != nil {
		t.Fatal(err)
	}
	if err := s.Revoke(ctx, c.ID, 1); err != nil {
		t.Fatal(err)
	}
	if _, err := s.ByToken(ctx, c.Token); !errors.Is(err, ErrNotFound) {
		t.Fatalf("token works after revoke: %v", err)
	}
	if _, _, err := s.Redeem(ctx, c.Code); !errors.Is(err, ErrNotFound) {
		t.Fatalf("code works after revoke: %v", err)
	}
	if _, err := add(t, s, sess); !errors.Is(err, ErrNotFound) {
		t.Fatalf("upload accepted after revoke: %v", err)
	}
	if keys, _ := s.RDB.Keys(ctx, "*").Result(); len(keys) != 0 {
		t.Fatalf("revoke left keys behind: %v", keys)
	}
	if err := s.Revoke(ctx, c.ID, 1); !errors.Is(err, ErrNotFound) {
		t.Fatalf("second revoke = %v", err)
	}
}

func TestANewSessionReplacesTheUsersOldOne(t *testing.T) {
	s, _ := newStore(t)
	ctx := context.Background()
	old := create(t, s, 1)
	other := create(t, s, 2)
	c, replaced, err := s.Create(ctx, 1, "another", "")
	if err != nil {
		t.Fatal(err)
	}
	if replaced != old.ID {
		t.Fatalf("replaced = %q, want %q", replaced, old.ID)
	}
	if _, err := s.ByToken(ctx, old.Token); !errors.Is(err, ErrNotFound) {
		t.Fatal("the replaced session still accepts its token")
	}
	if _, err := s.ByToken(ctx, c.Token); err != nil {
		t.Fatal(err)
	}
	if _, err := s.ByToken(ctx, other.Token); err != nil {
		t.Fatal("another user's session was revoked")
	}
}

func TestCodeIsRedeemedOnceForItsOwnToken(t *testing.T) {
	s, _ := newStore(t)
	ctx := context.Background()
	c := create(t, s, 1)
	typed := strings.ToLower(c.Code[:4]) + "-" + c.Code[4:]
	tok, sess, err := s.Redeem(ctx, typed)
	if err != nil {
		t.Fatal(err)
	}
	if sess.ID != c.ID || tok == c.Token || tok == "" {
		t.Fatalf("redeem gave %q for %+v", tok, sess)
	}
	if _, err := s.ByToken(ctx, tok); err != nil {
		t.Fatal(err)
	}
	if _, _, err := s.Redeem(ctx, c.Code); !errors.Is(err, ErrNotFound) {
		t.Fatalf("code redeemed twice: %v", err)
	}
	// Both tokens die with the session.
	if err := s.Revoke(ctx, c.ID, 1); err != nil {
		t.Fatal(err)
	}
	if _, err := s.ByToken(ctx, tok); !errors.Is(err, ErrNotFound) {
		t.Fatal("redeemed token survives revoke")
	}
	for _, bad := range []string{"", "ABC", strings.Repeat("Z", 20), "AAAAAAAA"} {
		if _, _, err := s.Redeem(ctx, bad); !errors.Is(err, ErrNotFound) {
			t.Errorf("Redeem(%q) = %v", bad, err)
		}
	}
}

func TestPhotoCountIsCapped(t *testing.T) {
	s, _ := newStore(t)
	ctx := context.Background()
	c := create(t, s, 1)
	for i := 1; i <= 3; i++ {
		sess, _ := s.ByToken(ctx, c.Token)
		if err := s.Attempt(ctx, sess); err != nil {
			t.Fatal(err)
		}
		m, err := add(t, s, sess)
		if err != nil {
			t.Fatal(err)
		}
		if m.Ordinal != i {
			t.Fatalf("photo %d got ordinal %d", i, m.Ordinal)
		}
	}
	sess, _ := s.ByToken(ctx, c.Token)
	if len(sess.Photos) != 3 {
		t.Fatalf("session lists %d photos", len(sess.Photos))
	}
	if err := s.Attempt(ctx, sess); !errors.Is(err, ErrFull) {
		t.Fatalf("Attempt on a full session = %v", err)
	}
	if _, err := add(t, s, sess); !errors.Is(err, ErrFull) {
		t.Fatalf("fourth photo = %v", err)
	}
}

func TestParallelUploadsCannotExceedTheCap(t *testing.T) {
	s, _ := newStore(t)
	ctx := context.Background()
	c := create(t, s, 1)
	sess, _ := s.ByToken(ctx, c.Token)
	var wg sync.WaitGroup
	var mu sync.Mutex
	stored := 0
	for range 10 {
		wg.Add(1)
		go func() {
			defer wg.Done()
			if _, err := add(t, s, sess); err == nil {
				mu.Lock()
				stored++
				mu.Unlock()
			}
		}()
	}
	wg.Wait()
	if stored != 3 {
		t.Fatalf("%d parallel uploads stored, cap is 3", stored)
	}
}

func TestFailedUploadsCountAsAttempts(t *testing.T) {
	s, _ := newStore(t)
	ctx := context.Background()
	c := create(t, s, 1)
	sess, _ := s.ByToken(ctx, c.Token)
	for i := 0; i < 5; i++ {
		if err := s.Attempt(ctx, sess); err != nil {
			t.Fatalf("attempt %d: %v", i+1, err)
		}
	}
	if err := s.Attempt(ctx, sess); !errors.Is(err, ErrAttempts) {
		t.Fatalf("sixth attempt = %v", err)
	}
}

func TestPhotosAreServedToTheOwnerOnly(t *testing.T) {
	s, _ := newStore(t)
	ctx := context.Background()
	c := create(t, s, 1)
	sess, _ := s.ByToken(ctx, c.Token)
	if _, err := add(t, s, sess); err != nil {
		t.Fatal(err)
	}
	owned, err := s.Owned(ctx, c.ID, 1)
	if err != nil {
		t.Fatal(err)
	}
	m, data, err := s.Photo(ctx, owned, 1)
	if err != nil {
		t.Fatal(err)
	}
	if string(data) != "jpeg bytes" || m.ContentType != "image/jpeg" || m.Width != 30 {
		t.Fatalf("photo = %+v %q", m, data)
	}
	if _, _, err := s.Photo(ctx, owned, 2); !errors.Is(err, ErrNotFound) {
		t.Fatalf("missing ordinal = %v", err)
	}
	if _, err := s.Owned(ctx, c.ID, 2); !errors.Is(err, ErrNotFound) {
		t.Fatal("another user reached the photos")
	}
}
