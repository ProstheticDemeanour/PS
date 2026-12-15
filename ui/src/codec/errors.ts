/** The byte stream broke the framing rules. The connection cannot be trusted after this. */
export class ProtocolError extends Error {
  public constructor(message: string, options?: ErrorOptions) {
    super(message, options);
    this.name = 'ProtocolError';
  }
}

/** A buffer descriptor from a JSON result does not match the binary section it points into. */
export class BufferDescriptorError extends Error {
  public constructor(message: string) {
    super(message);
    this.name = 'BufferDescriptorError';
  }
}
