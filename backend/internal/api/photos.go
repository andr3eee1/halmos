package api

import (
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"mime/multipart"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"

	"github.com/jackc/pgx/v5"

	"github.com/andr3eee1/halmos/backend/internal/photo"
)

// Proof photos: phone pictures of handwritten work, attached to proof
// submissions. Uploads are sanitised by package photo before anything is
// written; only the re-encoded image is stored.
const (
	maxPhotos      = 6
	maxPhotoBytes  = 10 << 20 // per uploaded file, before re-encoding
	maxUploadBytes = 64 << 20 // whole multipart request
)

func isMultipart(r *http.Request) bool {
	return strings.HasPrefix(r.Header.Get("Content-Type"), "multipart/form-data")
}

// readSubmissionForm parses a multipart proof submission: text fields plus
// up to maxPhotos files in the "photos" field.
func readSubmissionForm(r *http.Request) (url.Values, [][]byte, error) {
	if err := r.ParseMultipartForm(8 << 20); err != nil {
		var mbe *http.MaxBytesError
		if errors.As(err, &mbe) {
			return nil, nil, err
		}
		return nil, nil, errBadRequest("invalid multipart body: %v", err)
	}
	headers := r.MultipartForm.File["photos"]
	if len(headers) > maxPhotos {
		return nil, nil, errBadRequest("at most %d photos per submission", maxPhotos)
	}
	photos := make([][]byte, 0, len(headers))
	for i, h := range headers {
		if h.Size > maxPhotoBytes {
			return nil, nil, errBadRequest("photo %d is larger than %d MB", i+1, maxPhotoBytes>>20)
		}
		b, err := readPart(h)
		if err != nil {
			return nil, nil, err
		}
		photos = append(photos, b)
	}
	return url.Values(r.MultipartForm.Value), photos, nil
}

func readPart(h *multipart.FileHeader) ([]byte, error) {
	f, err := h.Open()
	if err != nil {
		return nil, err
	}
	defer f.Close()
	return io.ReadAll(io.LimitReader(f, maxPhotoBytes+1))
}

// processPhotos sanitises every upload, reporting which photo failed.
func processPhotos(raw [][]byte) ([]photo.Result, error) {
	out := make([]photo.Result, len(raw))
	for i, b := range raw {
		res, err := photo.Process(b)
		if errors.Is(err, photo.ErrUnsupported) || errors.Is(err, photo.ErrTooLarge) {
			return nil, errBadRequest("photo %d: %v", i+1, err)
		}
		if err != nil {
			return nil, err
		}
		out[i] = res
	}
	return out, nil
}

// savePhotos writes the images to the upload volume and records them inside
// the submission's transaction. It returns the paths written so the caller
// can remove them if the transaction does not commit.
func (s *Server) savePhotos(ctx context.Context, tx pgx.Tx, submissionID int64, photos []photo.Result) ([]string, error) {
	var written []string
	for i, p := range photos {
		suffix := make([]byte, 6)
		if _, err := rand.Read(suffix); err != nil {
			return written, err
		}
		ext := "jpg"
		if p.ContentType == "image/png" {
			ext = "png"
		}
		key := fmt.Sprintf("sub/%d/%d-%s.%s", submissionID, i+1, hex.EncodeToString(suffix), ext)
		path := filepath.Join(s.cfg.UploadDir, filepath.FromSlash(key))
		if err := os.MkdirAll(filepath.Dir(path), 0o750); err != nil {
			return written, err
		}
		if err := os.WriteFile(path, p.Data, 0o640); err != nil {
			return written, err
		}
		written = append(written, path)
		sum := sha256.Sum256(p.Data)
		if _, err := tx.Exec(ctx, `
			INSERT INTO submission_attachments (submission_id, ordinal, content_type, byte_size,
			                                    width, height, sha256, storage_key)
			VALUES ($1, $2, $3, $4, $5, $6, $7, $8)`,
			submissionID, i+1, p.ContentType, len(p.Data), p.Width, p.Height, sum[:], key); err != nil {
			return written, pgError(err)
		}
	}
	return written, nil
}

func removeFiles(paths []string) {
	for _, p := range paths {
		os.Remove(p)
	}
}

type attachmentOut struct {
	Ordinal  int    `json:"ordinal"`
	URL      string `json:"url"`
	Width    int    `json:"width"`
	Height   int    `json:"height"`
	ByteSize int    `json:"byte_size"`
}

func (s *Server) attachments(ctx context.Context, submissionID int64) ([]attachmentOut, error) {
	rows, err := s.db.Query(ctx, `
		SELECT ordinal, width, height, byte_size FROM submission_attachments
		 WHERE submission_id = $1 ORDER BY ordinal`, submissionID)
	if err != nil {
		return nil, err
	}
	return pgx.CollectRows(rows, func(row pgx.CollectableRow) (attachmentOut, error) {
		var a attachmentOut
		err := row.Scan(&a.Ordinal, &a.Width, &a.Height, &a.ByteSize)
		a.URL = fmt.Sprintf("/api/v1/submissions/%d/attachments/%d", submissionID, a.Ordinal)
		return a, err
	})
}

// getAttachment serves one proof photo to its author or to staff.
func (s *Server) getAttachment(w http.ResponseWriter, r *http.Request) error {
	u, err := requireUser(r)
	if err != nil {
		return err
	}
	id, err1 := strconv.ParseInt(r.PathValue("id"), 10, 64)
	ordinal, err2 := strconv.Atoi(r.PathValue("ordinal"))
	if err1 != nil || err2 != nil {
		return errNotFound("no such photo")
	}
	var owner int64
	var key, contentType string
	var created time.Time
	err = s.db.QueryRow(r.Context(), `
		SELECT s.user_id, a.storage_key, a.content_type, a.created_at
		  FROM submission_attachments a JOIN submissions s ON s.id = a.submission_id
		 WHERE a.submission_id = $1 AND a.ordinal = $2`, id, ordinal).
		Scan(&owner, &key, &contentType, &created)
	if errors.Is(err, pgx.ErrNoRows) || (err == nil && owner != u.ID && !u.staff()) {
		return errNotFound("no such photo")
	}
	if err != nil {
		return err
	}
	f, err := os.Open(filepath.Join(s.cfg.UploadDir, filepath.FromSlash(key)))
	if err != nil {
		s.log.Error("photo missing on disk", "submission", id, "ordinal", ordinal, "err", err)
		return errNotFound("photo is unavailable")
	}
	defer f.Close()
	w.Header().Set("Content-Type", contentType)
	w.Header().Set("Cache-Control", "private, max-age=86400")
	w.Header().Set("Content-Disposition", "inline")
	http.ServeContent(w, r, "", created, f)
	return nil
}
