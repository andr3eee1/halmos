// Phone handoff: the PC page opens an upload session and shows its link as
// a QR code; the phone page (/phone) uploads photos with the token from that
// link and nothing else. The token travels in the URL fragment, which the
// browser never sends to a server, so it stays out of access logs and
// Referer headers; the phone then presents it as a bearer header.

import { encode } from "uqr";

import { api, ApiError } from "@/api";

export interface HandoffPhoto {
  ordinal: number;
  content_type: string;
  width: number;
  height: number;
  byte_size: number;
}

export interface Handoff {
  id: string;
  expires_at: string;
  max_photos: number;
  photos: HandoffPhoto[];
  token?: string; // only in the response that created it
  code?: string;
}

export interface UploadStatus {
  expires_at: string;
  photos: number;
  max_photos: number;
}

// ------------------------------------------------------------ links

export function phoneLink(origin: string, token: string): string {
  return `${origin}/phone#t=${encodeURIComponent(token)}`;
}

// The short address shown next to the QR code, for typing the code instead.
export function shortLink(origin: string): string {
  return `${origin.replace(/^https?:\/\//, "")}/phone`;
}

export function tokenFromHash(hash: string): string | null {
  const params = new URLSearchParams(hash.replace(/^#/, ""));
  const t = params.get("t");
  return t && /^[A-Za-z0-9_-]{20,128}$/.test(t) ? t : null;
}

export function formatCode(code: string): string {
  return code.length === 8 ? `${code.slice(0, 4)}-${code.slice(4)}` : code;
}

// ------------------------------------------------------------ QR code

// qrModules encodes text as a QR code: a square of dark (true) modules,
// including a quiet-zone border.
export function qrModules(text: string): boolean[][] {
  return encode(text, { ecc: "M", border: 2 }).data;
}

// qrPath draws the dark modules as one SVG path, one unit per module;
// horizontal runs merge into a single rectangle.
export function qrPath(modules: boolean[][]): string {
  const parts: string[] = [];
  modules.forEach((row, y) => {
    let x = 0;
    while (x < row.length) {
      if (!row[x]) {
        x++;
        continue;
      }
      let end = x;
      while (end < row.length && row[end]) {
        end++;
      }
      parts.push(`M${x} ${y}h${end - x}v1h${x - end}z`);
      x = end;
    }
  });
  return parts.join("");
}

// ------------------------------------------------------------ the PC side

export function createHandoff(problem: string, contest?: string | null) {
  return api.post<{ handoff: Handoff }>("/photo-handoffs", {
    problem,
    contest: contest ?? "",
  });
}

export function getHandoff(id: string) {
  return api.get<{ handoff: Handoff }>(`/photo-handoffs/${id}`);
}

export async function fetchHandoffPhoto(
  id: string,
  p: HandoffPhoto,
): Promise<File> {
  const res = await fetch(`/api/v1/photo-handoffs/${id}/photos/${p.ordinal}`);
  if (!res.ok) {
    throw new ApiError(res.status, "http_error", "could not fetch the photo");
  }
  const ext = p.content_type === "image/png" ? "png" : "jpg";
  return new File([await res.blob()], `phone-${p.ordinal}.${ext}`, {
    type: p.content_type,
  });
}

// revokeHandoff ends the session. keepalive lets it finish while the page
// is being closed.
export function revokeHandoff(id: string): void {
  fetch(`/api/v1/photo-handoffs/${id}`, {
    method: "DELETE",
    keepalive: true,
  }).catch(() => {});
}

// missingPhotos lists the session's photos the page has not taken yet.
export function missingPhotos(
  photos: HandoffPhoto[],
  taken: ReadonlySet<number>,
): HandoffPhoto[] {
  return photos.filter((p) => !taken.has(p.ordinal));
}

// ------------------------------------------------------------ the phone side

async function phoneRequest<T>(
  method: string,
  path: string,
  token: string | null,
  body?: unknown,
): Promise<T> {
  const headers: Record<string, string> = {};
  if (token) {
    headers.Authorization = `Bearer ${token}`;
  }
  if (body !== undefined) {
    headers["Content-Type"] = "application/json";
  }
  const res = await fetch(`/api/v1/phone-upload${path}`, {
    method,
    headers,
    body: body === undefined ? undefined : JSON.stringify(body),
    credentials: "omit", // the phone needs no account, so sends no cookie
    referrerPolicy: "no-referrer",
  });
  const data = await res.json().catch(() => null);
  if (!res.ok) {
    throw toError(res.status, data);
  }
  return data as T;
}

function toError(status: number, data: unknown): ApiError {
  const err = (data as { error?: { code?: string; message?: string } } | null)
    ?.error;
  return new ApiError(
    status,
    err?.code ?? "http_error",
    err?.message ?? `request failed (${status})`,
  );
}

export function phoneStatus(token: string) {
  return phoneRequest<{ upload: UploadStatus }>("GET", "", token);
}

export function redeemCode(code: string) {
  return phoneRequest<{ token: string; upload: UploadStatus }>(
    "POST",
    "/redeem",
    null,
    { code },
  );
}

// Minimal XMLHttpRequest surface, so tests can stand in for the browser.
export interface Xhr {
  open(method: string, url: string): void;
  setRequestHeader(name: string, value: string): void;
  send(body: Blob): void;
  upload: { onprogress: ((e: ProgressEvent) => void) | null };
  onload: (() => void) | null;
  onerror: (() => void) | null;
  status: number;
  responseText: string;
  withCredentials: boolean;
}

// uploadPhoto sends one photo as the raw body, reporting progress 0..1.
// fetch() cannot report upload progress, hence XMLHttpRequest.
export function uploadPhoto(
  token: string,
  photo: Blob,
  onProgress: (fraction: number) => void,
  makeXhr: () => Xhr = () => new XMLHttpRequest() as unknown as Xhr,
): Promise<{ upload: UploadStatus }> {
  return new Promise((resolve, reject) => {
    const xhr = makeXhr();
    xhr.open("POST", "/api/v1/phone-upload/photos");
    xhr.withCredentials = false;
    xhr.setRequestHeader("Authorization", `Bearer ${token}`);
    xhr.setRequestHeader("Content-Type", photo.type || "image/jpeg");
    xhr.upload.onprogress = (e) => {
      if (e.lengthComputable && e.total > 0) {
        onProgress(Math.min(1, e.loaded / e.total));
      }
    };
    xhr.onload = () => {
      let data: unknown = null;
      try {
        data = JSON.parse(xhr.responseText);
      } catch {
        data = null;
      }
      if (xhr.status >= 200 && xhr.status < 300) {
        onProgress(1);
        resolve(data as { upload: UploadStatus });
      } else {
        reject(toError(xhr.status, data));
      }
    };
    xhr.onerror = () =>
      reject(
        new ApiError(0, "network", "upload failed; check your connection"),
      );
    xhr.send(photo);
  });
}
