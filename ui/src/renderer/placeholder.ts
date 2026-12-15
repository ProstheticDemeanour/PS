/**
 * Stage 4 smoke page: shows the core state and makes one real call.
 * Replaced by the React shell in stage 5.
 */
const statusElement = document.querySelector<HTMLElement>('#status');
const outputElement = document.querySelector<HTMLElement>('#output');
const buttonElement = document.querySelector<HTMLButtonElement>('#list-conductors');

function showState(event: { state: string; detail: string }): void {
  if (statusElement !== null) {
    statusElement.textContent = `core: ${event.state} (${event.detail})`;
  }
}

window.core.onStateChanged(showState);
void window.core.getState().then(showState);

buttonElement?.addEventListener('click', () => {
  const callId = crypto.randomUUID();
  void window.core.call({ callId, method: 'conductors.list', params: {} }).then((outcome) => {
    if (outputElement !== null) {
      outputElement.textContent = JSON.stringify(outcome, null, 2);
    }
  });
});
