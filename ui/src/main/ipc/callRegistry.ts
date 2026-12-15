/** Remembers which renderer call id belongs to which core request id, while the call is in flight. */
export class CallRegistry {
  private readonly coreIdByCallId = new Map<string, number>();
  private readonly callIdByCoreId = new Map<number, string>();

  public isInFlight(callId: string): boolean {
    return this.coreIdByCallId.has(callId);
  }

  public register(callId: string, coreId: number): void {
    this.coreIdByCallId.set(callId, coreId);
    this.callIdByCoreId.set(coreId, callId);
  }

  public findCoreId(callId: string): number | undefined {
    return this.coreIdByCallId.get(callId);
  }

  public findCallId(coreId: number): string | undefined {
    return this.callIdByCoreId.get(coreId);
  }

  public release(callId: string): void {
    const coreId = this.coreIdByCallId.get(callId);
    this.coreIdByCallId.delete(callId);
    if (coreId !== undefined) {
      this.callIdByCoreId.delete(coreId);
    }
  }
}
