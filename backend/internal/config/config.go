// Package config reads the API's environment (see docker/docker-compose.yml).
package config

import (
	"errors"
	"fmt"
	"os"
	"strconv"
	"time"
)

type Config struct {
	Env           string
	HTTPAddr      string
	PublicOrigin  string
	DatabaseURL   string
	RedisURL      string
	JudgeQueue    string
	TrialQueue    string
	RatingQueue   string
	EventsChannel string
	SeedKey       []byte
	SessionSecret []byte
	// CookieSecure marks the session cookie Secure; off only in development.
	CookieSecure bool
	// SubmitPerMinute caps submissions per user per minute.
	SubmitPerMinute int
	// BackgroundInterval paces contest finalization and the re-enqueue sweep.
	BackgroundInterval time.Duration
	// UploadDir holds proof photos (a Docker volume in production).
	UploadDir string
}

func Load() (Config, error) {
	c := Config{
		Env:           env("HALMOS_ENV", "production"),
		HTTPAddr:      env("HTTP_ADDR", ":8080"),
		PublicOrigin:  os.Getenv("PUBLIC_ORIGIN"),
		DatabaseURL:   os.Getenv("DATABASE_URL"),
		RedisURL:      os.Getenv("REDIS_URL"),
		JudgeQueue:    env("JUDGE_QUEUE_KEY", "halmos:judge:queue"),
		TrialQueue:    env("TRIAL_QUEUE_KEY", "halmos:judge:trial"),
		RatingQueue:   env("RATING_QUEUE_KEY", "halmos:rating:queue"),
		EventsChannel: env("EVENTS_CHANNEL", "halmos:events"),
		SeedKey:       []byte(os.Getenv("SEED_HMAC_KEY")),
		SessionSecret: []byte(os.Getenv("SESSION_SECRET")),
		UploadDir:     env("UPLOAD_DIR", "/data/uploads"),
	}
	c.CookieSecure = c.Env != "development"
	var err error
	if c.SubmitPerMinute, err = envInt("SUBMIT_PER_MINUTE", 12, 1, 600); err != nil {
		return c, err
	}
	secs, err := envInt("BACKGROUND_INTERVAL_SECONDS", 30, 1, 3600)
	if err != nil {
		return c, err
	}
	c.BackgroundInterval = time.Duration(secs) * time.Second
	switch {
	case c.DatabaseURL == "":
		return c, errors.New("DATABASE_URL is required")
	case c.RedisURL == "":
		return c, errors.New("REDIS_URL is required")
	case len(c.SeedKey) < 32:
		return c, errors.New("SEED_HMAC_KEY must be at least 32 characters")
	case len(c.SessionSecret) < 32:
		return c, errors.New("SESSION_SECRET must be at least 32 characters")
	}
	return c, nil
}

func env(k, def string) string {
	if v := os.Getenv(k); v != "" {
		return v
	}
	return def
}

func envInt(k string, def, lo, hi int) (int, error) {
	v := os.Getenv(k)
	if v == "" {
		return def, nil
	}
	n, err := strconv.Atoi(v)
	if err != nil || n < lo || n > hi {
		return 0, fmt.Errorf("%s must be an integer in [%d, %d]", k, lo, hi)
	}
	return n, nil
}
