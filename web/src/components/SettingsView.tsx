import type { DesktopUpdateState } from "../types";

export interface SettingsViewProps {
  hasDesktopUpdater: boolean;
  updateState: DesktopUpdateState | null;
  engineVersion: string;
  onSetCheckAuto: (enabled: boolean) => void;
  onSetAutoInstall: (enabled: boolean) => void;
  onCheckNow: () => void;
}

export function SettingsView({
  hasDesktopUpdater,
  updateState,
  engineVersion,
  onSetCheckAuto,
  onSetAutoInstall,
  onCheckNow,
}: SettingsViewProps) {
  const version = updateState?.current_version || engineVersion;
  const checkAuto = updateState ? updateState.check_automatically : true;
  const autoInstall = updateState ? updateState.auto_install : false;
  const checking = updateState ? updateState.checking : false;

  return (
    <div class="view-stack settings-view">
      <div class="view-header-bar">
        <h1 class="view-title">Settings</h1>
      </div>

      <section class="settings-section" aria-labelledby="settings-updates-heading">
        <h2 id="settings-updates-heading" class="settings-section-title">
          Updates
        </h2>

        <div class="settings-card">
          {hasDesktopUpdater ? (
            <>
              <div class="settings-row">
                <label class="settings-row-label" htmlFor="setting-check-auto">
                  Check for updates automatically
                </label>
                <button
                  id="setting-check-auto"
                  type="button"
                  role="switch"
                  aria-checked={checkAuto}
                  class={`settings-switch ${checkAuto ? "is-on" : ""}`}
                  onClick={() => onSetCheckAuto(!checkAuto)}
                >
                  <span class="settings-switch-thumb" />
                </button>
              </div>

              <div class="settings-row">
                <label class="settings-row-label" htmlFor="setting-auto-install">
                  Install updates automatically
                </label>
                <button
                  id="setting-auto-install"
                  type="button"
                  role="switch"
                  aria-checked={autoInstall}
                  class={`settings-switch ${autoInstall ? "is-on" : ""}`}
                  onClick={() => onSetAutoInstall(!autoInstall)}
                >
                  <span class="settings-switch-thumb" />
                </button>
              </div>

              <div class="settings-row">
                <span class="settings-version-text">
                  OmniTrade <span class="mono">{version}</span>
                  {updateState?.status_message ? (
                    <span class="settings-status-pill"> · {updateState.status_message}</span>
                  ) : null}
                </span>
                <button
                  type="button"
                  class="ghost-btn settings-check-btn"
                  disabled={checking}
                  onClick={onCheckNow}
                >
                  {checking ? "Checking…" : "Check Now"}
                </button>
              </div>
            </>
          ) : (
            <div class="settings-row">
              <span class="settings-version-text">
                OmniTrade <span class="mono">{version}</span>
              </span>
            </div>
          )}
        </div>
      </section>
    </div>
  );
}
