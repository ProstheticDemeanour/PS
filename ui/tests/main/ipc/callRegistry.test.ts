import { expect, test } from 'vitest';

import { CallRegistry } from '../../../src/main/ipc/callRegistry.ts';

test('a registered call can be looked up in both directions', () => {
  // Arrange
  const registry = new CallRegistry();

  // Act
  registry.register('call-a', 17);

  // Assert
  expect(registry.isInFlight('call-a')).toBe(true);
  expect(registry.findCoreId('call-a')).toBe(17);
  expect(registry.findCallId(17)).toBe('call-a');
});

test('releasing a call removes both directions', () => {
  // Arrange
  const registry = new CallRegistry();
  registry.register('call-a', 17);

  // Act
  registry.release('call-a');

  // Assert
  expect(registry.isInFlight('call-a')).toBe(false);
  expect(registry.findCallId(17)).toBeUndefined();
});

test('releasing an unknown call does nothing', () => {
  // Arrange
  const registry = new CallRegistry();

  // Act and assert
  expect(() => {
    registry.release('never-registered');
  }).not.toThrow();
});
