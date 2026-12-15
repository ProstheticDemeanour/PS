import { appendFileSync, mkdirSync } from 'node:fs';
import path from 'node:path';

/**
 * Keeps the most recent stderr lines in memory (for the "core crashed" screen)
 * and optionally appends every line to a log file with a timestamp.
 */
export class StderrCapture {
  private readonly maximumLines: number;
  private readonly logFilePath: string | undefined;
  private readonly recentLines: string[] = [];
  private unfinishedLine = '';

  public constructor(maximumLines: number, logFilePath?: string) {
    this.maximumLines = maximumLines;
    this.logFilePath = logFilePath;
    if (logFilePath !== undefined) {
      mkdirSync(path.dirname(logFilePath), { recursive: true });
    }
  }

  /** Accepts raw text from the pipe, which may end in the middle of a line. */
  public append(text: string): void {
    const pieces = (this.unfinishedLine + text).split(/\r?\n/);
    this.unfinishedLine = pieces.pop() ?? '';
    for (const line of pieces) {
      this.storeLine(line);
    }
  }

  /** Stores a trailing line that never got a newline, for example when the core crashed. */
  public flush(): void {
    if (this.unfinishedLine !== '') {
      this.storeLine(this.unfinishedLine);
      this.unfinishedLine = '';
    }
  }

  public getLines(): readonly string[] {
    return [...this.recentLines];
  }

  private storeLine(line: string): void {
    this.recentLines.push(line);
    if (this.recentLines.length > this.maximumLines) {
      this.recentLines.shift();
    }
    this.appendToLogFile(line);
  }

  private appendToLogFile(line: string): void {
    if (this.logFilePath === undefined) {
      return;
    }
    try {
      appendFileSync(this.logFilePath, `${new Date().toISOString()} ${line}\n`);
    } catch {
      // A full disk or a locked log must never take the client down. The ring buffer still has the line.
    }
  }
}
