package photo

import (
	"bytes"
	"encoding/binary"
	"errors"
	"image"
	"image/color"
	"image/jpeg"
	"image/png"
	"testing"
)

// testImage is white with a pure red block in the top-left corner, so
// orientation can be checked after lossy JPEG round trips.
func testImage(w, h int) *image.RGBA {
	img := image.NewRGBA(image.Rect(0, 0, w, h))
	for y := 0; y < h; y++ {
		for x := 0; x < w; x++ {
			c := color.RGBA{255, 255, 255, 255}
			if x < w/4 && y < h/4 {
				c = color.RGBA{255, 0, 0, 255}
			}
			img.SetRGBA(x, y, c)
		}
	}
	return img
}

// withOrientation splices an EXIF APP1 segment carrying the given
// orientation (and a fake GPS marker string) right after the JPEG SOI.
func withOrientation(t *testing.T, img image.Image, o uint16) []byte {
	t.Helper()
	var buf bytes.Buffer
	if err := jpeg.Encode(&buf, img, &jpeg.Options{Quality: 95}); err != nil {
		t.Fatal(err)
	}
	tiff := []byte("II*\x00\x08\x00\x00\x00") // little endian, IFD0 at offset 8
	tiff = append(tiff, 1, 0)                 // one entry
	entry := make([]byte, 12)
	binary.LittleEndian.PutUint16(entry[0:], 0x0112) // Orientation
	binary.LittleEndian.PutUint16(entry[2:], 3)      // SHORT
	binary.LittleEndian.PutUint32(entry[4:], 1)      // count
	binary.LittleEndian.PutUint16(entry[8:], o)
	tiff = append(tiff, entry...)
	tiff = append(tiff, 0, 0, 0, 0) // no next IFD
	tiff = append(tiff, []byte("GPS-SECRET-LOCATION")...)
	payload := append([]byte("Exif\x00\x00"), tiff...)
	app1 := []byte{0xFF, 0xE1, 0, 0}
	binary.BigEndian.PutUint16(app1[2:], uint16(len(payload)+2))
	app1 = append(app1, payload...)

	raw := buf.Bytes()
	out := append([]byte{}, raw[:2]...)
	out = append(out, app1...)
	return append(out, raw[2:]...)
}

func isRed(c color.Color) bool {
	r, g, b, _ := c.RGBA()
	return r > 0xC000 && g < 0x4000 && b < 0x4000
}

func decode(t *testing.T, res Result) image.Image {
	t.Helper()
	img, _, err := image.Decode(bytes.NewReader(res.Data))
	if err != nil {
		t.Fatal(err)
	}
	return img
}

func TestPortraitPhotoIsTurnedUpright(t *testing.T) {
	raw := withOrientation(t, testImage(400, 200), 6)
	if got := jpegOrientation(raw); got != 6 {
		t.Fatalf("orientation = %d, want 6", got)
	}
	res, err := Process(raw)
	if err != nil {
		t.Fatal(err)
	}
	if res.ContentType != "image/jpeg" || res.Width != 200 || res.Height != 400 {
		t.Fatalf("got %s %dx%d, want image/jpeg 200x400", res.ContentType, res.Width, res.Height)
	}
	// A 90° clockwise turn moves the top-left corner to the top-right.
	img := decode(t, res)
	if !isRed(img.At(res.Width-10, 10)) || isRed(img.At(10, 10)) {
		t.Fatal("red corner did not move to the top-right")
	}
}

func TestEveryOrientationProducesUprightDimensions(t *testing.T) {
	for o := uint16(1); o <= 8; o++ {
		res, err := Process(withOrientation(t, testImage(300, 100), o))
		if err != nil {
			t.Fatal(err)
		}
		wantW, wantH := 300, 100
		if o >= 5 {
			wantW, wantH = 100, 300
		}
		if res.Width != wantW || res.Height != wantH {
			t.Errorf("orientation %d: %dx%d, want %dx%d", o, res.Width, res.Height, wantW, wantH)
		}
	}
}

func TestMetadataIsStripped(t *testing.T) {
	res, err := Process(withOrientation(t, testImage(64, 64), 1))
	if err != nil {
		t.Fatal(err)
	}
	if bytes.Contains(res.Data, []byte("Exif")) || bytes.Contains(res.Data, []byte("GPS-SECRET")) {
		t.Fatal("EXIF metadata survived re-encoding")
	}
}

func TestLargePhotosAreScaledDown(t *testing.T) {
	var buf bytes.Buffer
	if err := png.Encode(&buf, testImage(3000, 1000)); err != nil {
		t.Fatal(err)
	}
	res, err := Process(buf.Bytes())
	if err != nil {
		t.Fatal(err)
	}
	if res.ContentType != "image/png" || res.Width != MaxSide || res.Height != 800 {
		t.Fatalf("got %s %dx%d, want image/png %dx800", res.ContentType, res.Width, res.Height, MaxSide)
	}
}

func TestRejectsNonImagesAndBombs(t *testing.T) {
	if _, err := Process([]byte("%PDF-1.7 not an image")); !errors.Is(err, ErrUnsupported) {
		t.Fatalf("err = %v, want ErrUnsupported", err)
	}
	if _, err := Process([]byte("<svg xmlns='http://www.w3.org/2000/svg'/>")); !errors.Is(err, ErrUnsupported) {
		t.Fatalf("svg: err = %v, want ErrUnsupported", err)
	}
	old := maxPixels
	maxPixels = 100
	defer func() { maxPixels = old }()
	var buf bytes.Buffer
	if err := png.Encode(&buf, testImage(20, 20)); err != nil {
		t.Fatal(err)
	}
	if _, err := Process(buf.Bytes()); !errors.Is(err, ErrTooLarge) {
		t.Fatalf("err = %v, want ErrTooLarge", err)
	}
}

func TestMalformedExifIsIgnored(t *testing.T) {
	for _, b := range [][]byte{
		nil,
		{0xFF, 0xD8},
		{0xFF, 0xD8, 0xFF, 0xE1, 0x00, 0x02},
		{0xFF, 0xD8, 0xFF, 0xE1, 0xFF, 0xFF, 'E', 'x'},
		append([]byte{0xFF, 0xD8, 0xFF, 0xE1, 0x00, 0x14}, []byte("Exif\x00\x00II*\x00\xFF\xFF\xFF\xFF\x00\x00")...),
	} {
		if o := jpegOrientation(b); o != 1 {
			t.Errorf("jpegOrientation(%x) = %d, want 1", b, o)
		}
	}
}
