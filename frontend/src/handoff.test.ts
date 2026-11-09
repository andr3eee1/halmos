import { describe, expect, it } from "vitest";

import {
  formatCode,
  missingPhotos,
  phoneLink,
  qrModules,
  qrPath,
  shortLink,
  tokenFromHash,
  uploadPhoto,
  type HandoffPhoto,
  type Xhr,
} from "./handoff";

const TOKEN = "q3J9xV_-a8Lw2mZk0pR4tY6uI1oE5sD7fG9hJ2kL3zX";

describe("handoff links", () => {
  it("keeps the token in the fragment, never the path or query", () => {
    const link = phoneLink("https://halmos.gg", TOKEN);
    const url = new URL(link);
    expect(url.pathname).toBe("/phone");
    expect(url.search).toBe("");
    expect(url.hash).toBe(`#t=${TOKEN}`);
  });

  it("reads the token back from the fragment", () => {
    expect(tokenFromHash(new URL(phoneLink("https://x", TOKEN)).hash)).toBe(
      TOKEN,
    );
    expect(tokenFromHash("")).toBeNull();
    expect(tokenFromHash("#t=")).toBeNull();
    expect(tokenFromHash("#t=short")).toBeNull();
    expect(tokenFromHash("#t=has spaces and <tags>")).toBeNull();
    expect(tokenFromHash("#x=" + TOKEN)).toBeNull();
  });

  it("shows a short typed link and a grouped code", () => {
    expect(shortLink("https://halmos.gg")).toBe("halmos.gg/phone");
    expect(shortLink("http://localhost:5173")).toBe("localhost:5173/phone");
    expect(formatCode("ABCDEFGH")).toBe("ABCD-EFGH");
  });
});

describe("QR code", () => {
  it("encodes the link as a square with a quiet zone", () => {
    const m = qrModules(phoneLink("https://halmos.gg", TOKEN));
    expect(m.length).toBeGreaterThanOrEqual(25);
    expect(m.every((row) => row.length === m.length)).toBe(true);
    // Border modules stay light; the finder pattern's corner is dark.
    expect(m[0].some(Boolean)).toBe(false);
    expect(m[2][2]).toBe(true);
  });

  it("draws horizontal runs as single rectangles", () => {
    const path = qrPath([
      [false, true, true, false],
      [true, false, false, true],
    ]);
    expect(path).toBe("M1 0h2v1h-2zM0 1h1v1h-1zM3 1h1v1h-1z");
    expect(qrPath([[false]])).toBe("");
  });
});

describe("missingPhotos", () => {
  const photo = (ordinal: number): HandoffPhoto => ({
    ordinal,
    content_type: "image/jpeg",
    width: 1,
    height: 1,
    byte_size: 1,
  });
  it("lists only photos the page has not taken", () => {
    const got = missingPhotos([photo(1), photo(2), photo(3)], new Set([1, 3]));
    expect(got.map((p) => p.ordinal)).toEqual([2]);
  });
});

class FakeXhr implements Xhr {
  upload: { onprogress: ((e: ProgressEvent) => void) | null } = {
    onprogress: null,
  };
  onload: (() => void) | null = null;
  onerror: (() => void) | null = null;
  status = 0;
  responseText = "";
  withCredentials = true;
  method = "";
  url = "";
  headers: Record<string, string> = {};
  body: Blob | null = null;
  open(method: string, url: string) {
    this.method = method;
    this.url = url;
  }
  setRequestHeader(name: string, value: string) {
    this.headers[name] = value;
  }
  send(body: Blob) {
    this.body = body;
  }
  progress(loaded: number, total: number) {
    this.upload.onprogress?.({
      lengthComputable: true,
      loaded,
      total,
    } as ProgressEvent);
  }
  respond(status: number, body: unknown) {
    this.status = status;
    this.responseText = JSON.stringify(body);
    this.onload?.();
  }
}

describe("uploadPhoto", () => {
  const blob = new Blob(["jpeg"], { type: "image/jpeg" });

  it("sends the token as a bearer header, without cookies, and reports progress", async () => {
    const xhr = new FakeXhr();
    const seen: number[] = [];
    const done = uploadPhoto(
      TOKEN,
      blob,
      (f) => seen.push(f),
      () => xhr,
    );
    expect(xhr.method).toBe("POST");
    expect(xhr.url).toBe("/api/v1/phone-upload/photos");
    expect(xhr.url).not.toContain(TOKEN);
    expect(xhr.headers.Authorization).toBe(`Bearer ${TOKEN}`);
    expect(xhr.headers["Content-Type"]).toBe("image/jpeg");
    expect(xhr.withCredentials).toBe(false);
    expect(xhr.body).toBe(blob);
    xhr.progress(1, 4);
    xhr.progress(3, 4);
    const upload = { expires_at: "x", photos: 1, max_photos: 6 };
    xhr.respond(201, { photo: { ordinal: 1 }, upload });
    await expect(done).resolves.toEqual({ photo: { ordinal: 1 }, upload });
    expect(seen).toEqual([0.25, 0.75, 1]);
  });

  it("turns API errors into ApiError with the server's code", async () => {
    const xhr = new FakeXhr();
    const done = uploadPhoto(
      TOKEN,
      blob,
      () => {},
      () => xhr,
    );
    xhr.respond(410, {
      error: { code: "expired", message: "this upload link has expired" },
    });
    await expect(done).rejects.toMatchObject({
      status: 410,
      code: "expired",
      message: "this upload link has expired",
    });
  });

  it("reports network failures", async () => {
    const xhr = new FakeXhr();
    const done = uploadPhoto(
      TOKEN,
      blob,
      () => {},
      () => xhr,
    );
    xhr.onerror?.();
    await expect(done).rejects.toMatchObject({ status: 0, code: "network" });
  });
});
