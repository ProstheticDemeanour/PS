const MODULUS = 2147483647;
const MULTIPLIER = 48271;

/**
 * Deterministic generator (Park-Miller minimal standard). The product of the state and the
 * multiplier stays below 2^53, so plain number arithmetic is exact and no bit operators are needed.
 * Chosen over a property-testing library to avoid adding a dependency for this one use.
 */
export class SeededRandom {
  private state: number;

  public constructor(seed: number) {
    if (!Number.isInteger(seed) || seed < 1 || seed >= MODULUS) {
      throw new RangeError(`Seed must be an integer in [1, ${String(MODULUS - 1)}].`);
    }
    this.state = seed;
  }

  /** Uniform float in [0, 1). */
  public nextFloat(): number {
    this.state = (this.state * MULTIPLIER) % MODULUS;
    return (this.state - 1) / (MODULUS - 1);
  }

  /** Uniform integer in [minimum, maximum], both inclusive. */
  public nextIntInclusive(minimum: number, maximum: number): number {
    return minimum + Math.floor(this.nextFloat() * (maximum - minimum + 1));
  }
}
