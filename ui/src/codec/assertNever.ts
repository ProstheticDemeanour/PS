/**
 * Compile-time proof that a switch handled every case of a union.
 * If a new member is added and not handled, the call site stops compiling.
 */
export function assertNever(unexpectedValue: never): never {
  throw new Error(`Unhandled union member: ${JSON.stringify(unexpectedValue)}`);
}
