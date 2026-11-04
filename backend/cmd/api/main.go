// Command api serves the halmos.gg HTTP API.
//
//	api                         run the server (env: see internal/config)
//	api promote HANDLE ROLE     set a user's role: member, setter or admin
package main

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"net/http"
	"os"
	"os/signal"
	"syscall"
	"time"

	"github.com/jackc/pgx/v5/pgxpool"
	"github.com/redis/go-redis/v9"

	"github.com/andr3eee1/halmos/backend/internal/api"
	"github.com/andr3eee1/halmos/backend/internal/config"
)

func main() {
	log := slog.New(slog.NewJSONHandler(os.Stderr, nil))
	if len(os.Args) > 1 {
		if os.Args[1] == "promote" && len(os.Args) == 4 {
			if err := promote(os.Args[2], os.Args[3]); err != nil {
				fmt.Fprintln(os.Stderr, err)
				os.Exit(1)
			}
			return
		}
		fmt.Fprintln(os.Stderr, "usage: api [promote HANDLE member|setter|admin]")
		os.Exit(2)
	}
	if err := run(log); err != nil {
		log.Error("fatal", "err", err)
		os.Exit(1)
	}
}

func connect(ctx context.Context, url string) (*pgxpool.Pool, error) {
	pc, err := pgxpool.ParseConfig(url)
	if err != nil {
		return nil, fmt.Errorf("DATABASE_URL: %w", err)
	}
	pc.MaxConns = 20
	pc.MaxConnIdleTime = 5 * time.Minute
	return pgxpool.NewWithConfig(ctx, pc)
}

func run(log *slog.Logger) error {
	cfg, err := config.Load()
	if err != nil {
		return err
	}
	ctx, stop := signal.NotifyContext(context.Background(), syscall.SIGINT, syscall.SIGTERM)
	defer stop()

	db, err := connect(ctx, cfg.DatabaseURL)
	if err != nil {
		return err
	}
	defer db.Close()
	ropt, err := redis.ParseURL(cfg.RedisURL)
	if err != nil {
		return fmt.Errorf("REDIS_URL: %w", err)
	}
	rdb := redis.NewClient(ropt)
	defer rdb.Close()

	// Dependencies come up in parallel under compose; wait up to 60s.
	deadline := time.Now().Add(60 * time.Second)
	for {
		perr := db.Ping(ctx)
		rerr := rdb.Ping(ctx).Err()
		if perr == nil && rerr == nil {
			break
		}
		if time.Now().After(deadline) {
			return fmt.Errorf("dependencies unavailable: postgres=%v redis=%v", perr, rerr)
		}
		select {
		case <-ctx.Done():
			return nil
		case <-time.After(time.Second):
		}
	}

	srv := api.New(cfg, db, rdb, log)
	go srv.RunEvents(ctx)
	go srv.RunBackground(ctx)

	hs := &http.Server{
		Addr:              cfg.HTTPAddr,
		Handler:           srv.Handler(),
		ReadHeaderTimeout: 10 * time.Second,
		ReadTimeout:       30 * time.Second,
		IdleTimeout:       120 * time.Second,
		// No WriteTimeout: it would sever long-lived WebSocket connections.
	}
	errc := make(chan error, 1)
	go func() { errc <- hs.ListenAndServe() }()
	log.Info("api listening", "addr", cfg.HTTPAddr, "env", cfg.Env)

	select {
	case err := <-errc:
		if !errors.Is(err, http.ErrServerClosed) {
			return err
		}
	case <-ctx.Done():
	}
	shutdown, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	log.Info("api shutting down")
	return hs.Shutdown(shutdown)
}

func promote(handle, role string) error {
	if role != "member" && role != "setter" && role != "admin" {
		return errors.New("role must be member, setter or admin")
	}
	url := os.Getenv("DATABASE_URL")
	if url == "" {
		return errors.New("DATABASE_URL is not set")
	}
	ctx := context.Background()
	db, err := connect(ctx, url)
	if err != nil {
		return err
	}
	defer db.Close()
	tag, err := db.Exec(
		ctx,
		`UPDATE users SET role = $2::user_role WHERE handle = $1`,
		handle,
		role,
	)
	if err != nil {
		return err
	}
	if tag.RowsAffected() == 0 {
		return fmt.Errorf("no user with handle %q", handle)
	}
	fmt.Printf("%s is now %s\n", handle, role)
	return nil
}
