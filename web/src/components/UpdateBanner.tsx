import { useState } from "preact/hooks";
import type { DesktopUpdateState } from "../types";

export interface UpdateBannerProps {
  state: DesktopUpdateState;
  onInstall: (autoInstall: boolean) => void;
  onRemindLater: () => void;
  onSkip: (version: string) => void;
}

function renderNotesLines(notes: string): { isBullet: boolean; text: string }[] {
  return notes
    .split(/\r?\n/)
    .map((line) => line.trim())
    .filter((line) => line.length > 0)
    .slice(0, 8)
    .map((line) => {
      const cleaned = line.replace(/^#{1,4}\s+/, "");
      if (/^[-*•]\s+/.test(cleaned)) {
        return { isBullet: true, text: cleaned.replace(/^[-*•]\s+/, "") };
      }
      return { isBullet: false, text: cleaned };
    });
}

export function UpdateBanner({
  state,
  onInstall,
  onRemindLater,
  onSkip,
}: UpdateBannerProps) {
  const [autoFuture, setAutoFuture] = useState<boolean>(false);

  if (typeof window === "undefined" || typeof window.pqUpdate !== "function") {
    return null;
  }
  if (!state.show_banner) {
    return null;
  }

  const lines = renderNotesLines(state.release_notes || "");

  return (
    <section
      class="update-banner"
      role="region"
      aria-label="Software update available"
    >
      <div class="update-banner-top">
        <div class="update-banner-lead">
          <div class="update-banner-title">
            OmniTrade {state.latest_version} is available — you have{" "}
            <span class="mono">{state.current_version}</span>
          </div>
          {lines.length > 0 && (
            <div class="update-banner-notes">
              {lines.map((item, idx) =>
                item.isBullet ? (
                  <div key={idx} class="update-note-bullet">
                    <span class="update-note-dot" aria-hidden="true">·</span>
                    <span>{item.text}</span>
                  </div>
                ) : (
                  <div key={idx} class="update-note-line">
                    {item.text}
                  </div>
                )
              )}
            </div>
          )}
        </div>

        <div class="update-banner-actions">
          <button
            type="button"
            class="primary-btn"
            disabled={state.installing}
            onClick={() => onInstall(autoFuture)}
          >
            {state.installing ? "Installing…" : "Install Update"}
          </button>
          <button
            type="button"
            class="ghost-btn"
            disabled={state.installing}
            onClick={onRemindLater}
          >
            Remind Me Later
          </button>
          <button
            type="button"
            class="ghost-btn update-skip-btn"
            disabled={state.installing}
            onClick={() => onSkip(state.latest_version)}
          >
            Skip This Version
          </button>
        </div>
      </div>

      <div class="update-banner-foot">
        <label class="update-auto-checkbox">
          <input
            type="checkbox"
            checked={autoFuture}
            disabled={state.installing}
            onChange={(e) => setAutoFuture((e.currentTarget as HTMLInputElement).checked)}
          />
          <span>Automatically download and install updates in the future</span>
        </label>
        {state.last_error && (
          <span class="update-banner-error" role="alert">
            {state.last_error}
          </span>
        )}
        {!state.last_error && state.status_message && (
          <span class="update-banner-status">{state.status_message}</span>
        )}
      </div>
    </section>
  );
}
