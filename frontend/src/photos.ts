// Client-side shrinking of proof photos before upload. A phone photo is
// typically 3-8 MB; scaled to 2400 px it is a few hundred KB, which matters on
// mobile data. The server re-validates and re-encodes everything anyway, so
// any failure here simply falls back to uploading the original file.

export const MAX_PHOTOS = 6;
const MAX_SIDE = 2400;
const SMALL_ENOUGH = 1_500_000;

export async function shrinkPhoto(file: File): Promise<Blob> {
  try {
    // "from-image" applies the camera's EXIF orientation while decoding.
    const bitmap = await createImageBitmap(file, {
      imageOrientation: "from-image",
    });
    const scale = Math.min(1, MAX_SIDE / Math.max(bitmap.width, bitmap.height));
    if (scale === 1 && file.size <= SMALL_ENOUGH) {
      bitmap.close();
      return file;
    }
    const canvas = document.createElement("canvas");
    canvas.width = Math.round(bitmap.width * scale);
    canvas.height = Math.round(bitmap.height * scale);
    canvas
      .getContext("2d")!
      .drawImage(bitmap, 0, 0, canvas.width, canvas.height);
    bitmap.close();
    const blob = await new Promise<Blob | null>((resolve) =>
      canvas.toBlob(resolve, "image/jpeg", 0.85),
    );
    return blob ?? file;
  } catch {
    return file;
  }
}
