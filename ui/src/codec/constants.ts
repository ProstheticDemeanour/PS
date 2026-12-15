/** Size of the fixed frame header: two little-endian u32 values. */
export const FRAME_HEADER_BYTES = 8;

/** The JSON section is padded to a multiple of this, so the binary section starts aligned. */
export const FRAME_ALIGNMENT_BYTES = 8;

/** Largest frame (header + json + binary) either side may send or accept: 1 GiB. */
export const MAX_FRAME_BYTES = 1024 * 1024 * 1024;

/** Padding byte for the JSON section: an ASCII space, which JSON treats as whitespace. */
export const JSON_PADDING_BYTE = 0x20;

/** Byte width of one float64 value in a binary buffer. */
export const FLOAT64_BYTES = 8;
