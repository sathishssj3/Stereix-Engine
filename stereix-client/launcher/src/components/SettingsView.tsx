import { useState, useEffect } from 'react';
import type { VRConfig, UpdateStatus, VRStatus, SystemHealthReport } from '../types';
import { ConfirmModal } from './ConfirmModal';

interface SettingsViewProps {
  vrStatus: VRStatus;
  updateStatus: UpdateStatus | null;
  onUpdateStatusChange: (st: UpdateStatus) => void;
  onRescan?: () => Promise<void>;
}

export function SettingsView({
  vrStatus,
  updateStatus,
  onUpdateStatusChange,
  onRescan: _onRescan,
}: SettingsViewProps) {
  const [checking, setChecking] = useState(false);
  const [feedbackMsg, setFeedbackMsg] = useState<string | null>(null);
  const [resetModalOpen, setResetModalOpen] = useState(false);
  const [healthReport, setHealthReport] = useState<SystemHealthReport | null>(null);
  const [checkingHealth, setCheckingHealth] = useState(false);
  const [exportingZip, setExportingZip] = useState(false);
  const [zipMessage, setZipMessage] = useState<string | null>(null);

  const handleCheckHealth = async () => {
    if (!window.ag?.doctor?.check) return;
    setCheckingHealth(true);
    try {
      const report = await window.ag.doctor.check();
      setHealthReport(report);
    } catch (e) {
      console.error('System doctor check failed:', e);
    } finally {
      setCheckingHealth(false);
    }
  };

  const handleApplyFix = async (actionId: string) => {
    if (!window.ag?.doctor?.applyFix) return;
    try {
      await window.ag.doctor.applyFix(actionId);
      setTimeout(handleCheckHealth, 1000);
    } catch (e) {
      console.error('Apply fix failed:', e);
    }
  };

  const handleExportZip = async () => {
    if (!window.ag?.log?.export) return;
    setExportingZip(true);
    setZipMessage(null);
    try {
      const res = await window.ag.log.export([]);
      if (res && res.success) {
        setZipMessage(`Exported: ${res.path}`);
        setTimeout(() => setZipMessage(null), 5000);
      }
    } catch (e) {
      console.error('Export zip failed:', e);
    } finally {
      setExportingZip(false);
    }
  };

  const activeVersion = updateStatus?.version 
    ? (updateStatus.version.startsWith('v') ? updateStatus.version : `v${updateStatus.version}`) 
    : 'v0.1.90';

  // Global default config persisted in localStorage
  const [globalConfig, setGlobalConfig] = useState<VRConfig>(() => {
    try {
      const saved = localStorage.getItem('nexvr_global_config');
      if (saved) return JSON.parse(saved);
    } catch {}
    return {
      useRecommendedResolution: true,
      srgbCorrection: true,
      depthSubmission: false,
      motionAimSensitivity: 1.0,
      rawInputMode: true,
      autoInjectOnLaunch: true,
      aiInpainting: true,
      performanceOverlay: false,
      hapticFeedback: true,
    };
  });

  useEffect(() => {
    if (window.ag && window.ag.config) {
      window.ag.config.read('global').then((cfg: VRConfig) => {
        if (cfg) {
          setGlobalConfig(prev => ({ ...prev, ...cfg }));
        }
      }).catch(() => {});
    }
  }, []);

  const saveGlobalConfig = (updated: VRConfig) => {
    setGlobalConfig(updated);
    try {
      localStorage.setItem('nexvr_global_config', JSON.stringify(updated));
    } catch {}
    if (window.ag && window.ag.config) {
      window.ag.config.write('global', updated).catch(() => {});
    }
  };

  const handleResetDefaults = () => {
    setResetModalOpen(true);
  };

  const confirmResetDefaults = () => {
    setResetModalOpen(false);
    const defaults: VRConfig = {
      useRecommendedResolution: true,
      srgbCorrection: true,
      depthSubmission: false,
      motionAimSensitivity: 1.0,
      rawInputMode: true,
      autoInjectOnLaunch: true,
      aiInpainting: true,
      performanceOverlay: false,
      hapticFeedback: true,
    };
    saveGlobalConfig(defaults);
    setFeedbackMsg('Display & stereo projection settings restored to recommended factory defaults.');
    setTimeout(() => setFeedbackMsg(null), 4000);
  };

  const handleCheckUpdate = async () => {
    if (checking) return;
    setChecking(true);
    setFeedbackMsg('Querying GitHub Releases for engine updates...');
    try {
      if (window.ag && window.ag.update) {
        const res = await window.ag.update.check();
        onUpdateStatusChange(res);
        if (res.error) {
          setFeedbackMsg(`Notice: ${res.error}`);
        } else if (res.updated) {
          setFeedbackMsg(`Hotfix v${res.version} installed! Restart launcher or inject to apply.`);
        } else if (res.hasUpdate) {
          setFeedbackMsg(`Update v${res.version} downloaded successfully.`);
        } else {
          setFeedbackMsg('Your Stereix Engine launcher is up to date.');
        }
      }
    } catch (e: any) {
      setFeedbackMsg(`Check failed: ${e?.message || 'Network error'}`);
    } finally {
      setChecking(false);
      setTimeout(() => setFeedbackMsg(null), 6000);
    }
  };

  const handleOpenUpdatesFolder = () => {
    if (window.ag && window.ag.update && window.ag.update.openFolder) {
      window.ag.update.openFolder();
    }
  };

  const handleRollbackUpdate = async () => {
    if (checking || !window.ag?.update?.rollback) return;
    setChecking(true);
    setFeedbackMsg('Rolling back to previous verified OTA engine snapshot (N-1)...');
    try {
      const rb = await window.ag.update.rollback();
      if (rb?.ok && rb.restoredVersion) {
        const st = await window.ag.update.getStatus();
        onUpdateStatusChange({
          checking: false,
          hasUpdate: false,
          updated: st.timestamp > 0,
          version: st.version,
          previousVersion: st.previousVersion,
          canRollback: st.canRollback,
          changelog: st.changelog,
          features: st.features,
          fixes: st.fixes,
        });
        setFeedbackMsg(`Rolled back cleanly to verified v${rb.restoredVersion}.`);
      } else {
        setFeedbackMsg(`Rollback unavailable: ${rb?.error || 'No verified backup'}`);
      }
    } catch (e: any) {
      setFeedbackMsg(`Rollback failed: ${e?.message || 'Error restoring backup'}`);
    } finally {
      setChecking(false);
      setTimeout(() => setFeedbackMsg(null), 6000);
    }
  };

  const Toggle = ({ value, onToggle }: { value: boolean; onToggle: () => void }) => (
    <div className={`ag-toggle ${value ? 'on' : 'off'}`} onClick={onToggle} />
  );

  const sectionLabel = (title: string, subtitle?: string, actionButton?: React.ReactNode) => (
    <div style={{ marginBottom: 14, display: 'flex', justifyContent: 'space-between', alignItems: 'flex-start', flexWrap: 'wrap', gap: 10 }}>
      <div>
        <div style={{
          fontSize: 13.5,
          fontFamily: 'var(--ag-font-display)',
          color: '#FFFFFF',
          letterSpacing: '0.08em',
          fontWeight: 700,
          textTransform: 'uppercase',
          display: 'flex',
          alignItems: 'center',
          gap: 8,
        }}>
          <span style={{ 
            width: 3, 
            height: 13, 
            background: 'var(--ag-accent)', 
            borderRadius: 2,
            boxShadow: 'none' 
          }} />
          {title}
        </div>
        {subtitle && (
          <div style={{
            fontSize: 11.5,
            fontFamily: 'var(--ag-font-ui)',
            color: '#848884',
            marginTop: 4,
            paddingLeft: 11,
            lineHeight: 1.4,
          }}>
            {subtitle}
          </div>
        )}
      </div>
      {actionButton}
    </div>
  );

  return (
    <div
      className="fast-smooth-scroll"
      style={{
        flex: 1,
        padding: '32px 36px',
        overflowY: 'auto',
        background: '#000000',
      }}
    >
      <div className="settings-open-anim settings-tab-enter" style={{ maxWidth: 820, margin: '0 auto' }}>
        
        {/* Header with Title & Live Telemetry Pill */}
        <div 
          className="settings-item-enter"
          style={{ 
            display: 'flex', 
            justifyContent: 'space-between', 
            alignItems: 'flex-start', 
            marginBottom: 28,
            borderBottom: '1px solid rgba(255, 255, 255, 0.06)',
            paddingBottom: 20
          }}
        >
          <div>
            <h1
              style={{
                fontSize: 24,
                fontWeight: 800,
                fontFamily: 'var(--ag-font-display)',
                letterSpacing: '0.08em',
                color: '#FFF',
                margin: '0 0 6px 0',
              }}
            >
              SETTINGS
            </h1>
            <div style={{
              fontSize: 12.5,
              fontFamily: 'var(--ag-font-ui)',
              color: '#848884',
            }}>
              Global Engine Runtime, Stereo Reprojection &amp; Tracking Configuration
            </div>
          </div>

          <div style={{ display: 'flex', alignItems: 'center', gap: 10 }}>
            <span style={{
              display: 'inline-flex',
              alignItems: 'center',
              gap: 6,
              fontSize: 14,
              fontFamily: 'var(--ag-font-mono)',
              letterSpacing: '0.06em',
              color: 'var(--ag-accent)',
              background: 'transparent',
              border: 'none',
              padding: 0,
              fontWeight: 800,
            }}>
              <span style={{ width: 6, height: 6, borderRadius: '50%', background: 'var(--ag-accent)' }} />
              {activeVersion}
            </span>
          </div>
        </div>

        {/* Global Feedback Banner */}
        {feedbackMsg && (
          <div
            className="fade-in"
            style={{
              marginBottom: 22,
              padding: '10px 14px',
              borderRadius: 4,
              fontSize: 11.5,
              fontFamily: 'var(--ag-font-mono)',
              color: feedbackMsg.includes('installed') || feedbackMsg.includes('up to date') || feedbackMsg.includes('synchronized') || feedbackMsg.includes('restored')
                ? '#FFFFFF'
                : 'var(--ag-accent)',
              background: 'rgba(255, 255, 255, 0.02)',
              border: '1px solid rgba(255, 255, 255, 0.08)',
              display: 'flex',
              alignItems: 'center',
              gap: 8,
            }}
          >
            <span style={{ fontSize: 13 }}>ℹ</span>
            <span>{feedbackMsg}</span>
          </div>
        )}

        {/* ========================================================= */}
        {/* 1. ENGINE UPDATE & RUNTIME CHANNEL */}
        {/* ========================================================= */}
        <div className="settings-item-enter stagger-1" style={{ marginBottom: 32 }}>
          {sectionLabel('ENGINE UPDATE CHANNEL', 'Automated Over-The-Air binary delivery & release changelog')}
          
          <div className="settings-card" style={{ padding: '22px 24px' }}>
            {/* Top row: Status & Actions */}
            <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', flexWrap: 'wrap', gap: 14, marginBottom: 18 }}>
              <div>
                <div style={{ display: 'flex', alignItems: 'center', gap: 10, marginBottom: 4 }}>
                  <span style={{ fontSize: 17, fontWeight: 700, color: '#FFF', fontFamily: 'var(--ag-font-display)', letterSpacing: '0.03em' }}>
                    Stereix Engine {activeVersion}
                  </span>
                  <span style={{
                    width: 3.5,
                    height: 14,
                    background: '#CC0000',
                    borderRadius: 999,
                    display: 'inline-block',
                    flexShrink: 0
                  }} />
                  <span style={{
                    fontSize: 11,
                    fontFamily: 'var(--ag-font-mono)',
                    color: 'var(--ag-accent)',
                    background: 'transparent',
                    border: 'none',
                    padding: 0,
                    fontWeight: 800,
                    letterSpacing: '0.06em'
                  }}>
                    {updateStatus?.updated ? 'HOTFIX ACTIVE' : 'UP TO DATE'}
                  </span>
                </div>
                <div style={{ fontSize: 11, color: 'var(--ag-text-dim)', fontFamily: 'var(--ag-font-mono)', letterSpacing: '0.04em' }}>
                  CHANNEL // STABLE RELEASE (MSVC x64 WIN64)
                </div>
              </div>

              <div style={{ display: 'flex', gap: 10, alignItems: 'center' }}>
                {updateStatus?.canRollback && (
                  <button
                    onClick={handleRollbackUpdate}
                    disabled={checking}
                    title={`Restore verified N-1 build (${updateStatus.previousVersion || 'previous'})`}
                    style={{
                      background: 'rgba(245, 196, 105, 0.08)',
                      border: '1px solid rgba(245, 196, 105, 0.45)',
                      color: '#F5C469',
                      borderRadius: 4,
                      padding: '7px 14px',
                      fontFamily: 'var(--ag-font-display)',
                      fontSize: 11,
                      letterSpacing: '0.06em',
                      fontWeight: 700,
                      cursor: checking ? 'wait' : 'pointer',
                      transition: 'all 0.2s ease',
                    }}
                  >
                    ROLLBACK ({updateStatus.previousVersion || 'N-1'})
                  </button>
                )}
                <button
                  onClick={handleOpenUpdatesFolder}
                  style={{
                    background: 'rgba(255, 255, 255, 0.035)',
                    border: '1px solid rgba(255, 255, 255, 0.12)',
                    boxShadow: 'inset 0 1px 0 rgba(255, 255, 255, 0.06)',
                    color: 'var(--ag-text-primary)',
                    borderRadius: 4,
                    padding: '7px 15px',
                    fontFamily: 'var(--ag-font-display)',
                    fontSize: 11.5,
                    letterSpacing: '0.06em',
                    fontWeight: 600,
                    cursor: 'pointer',
                    transition: 'all 0.2s ease',
                  }}
                  onMouseEnter={e => { e.currentTarget.style.borderColor = 'rgba(255, 255, 255, 0.3)'; e.currentTarget.style.background = 'rgba(255, 255, 255, 0.07)'; }}
                  onMouseLeave={e => { e.currentTarget.style.borderColor = 'rgba(255, 255, 255, 0.12)'; e.currentTarget.style.background = 'rgba(255, 255, 255, 0.035)'; }}
                >
                  OPEN FOLDER
                </button>
                <button
                  onClick={handleCheckUpdate}
                  disabled={checking}
                  style={{
                    background: '#CC0000',
                    border: '1px solid #CC0000',
                    boxShadow: 'none',
                    color: '#FFFFFF',
                    borderRadius: 4,
                    padding: '7px 18px',
                    fontFamily: 'var(--ag-font-display)',
                    fontSize: 11.5,
                    letterSpacing: '0.08em',
                    fontWeight: 800,
                    cursor: checking ? 'wait' : 'pointer',
                    opacity: checking ? 0.6 : 1,
                    transition: 'all 0.2s ease',
                  }}
                  onMouseEnter={e => {
                    if (!checking) {
                      e.currentTarget.style.background = '#E60000';
                      e.currentTarget.style.borderColor = '#FF1A1A';
                    }
                  }}
                  onMouseLeave={e => {
                    if (!checking) {
                      e.currentTarget.style.background = '#CC0000';
                      e.currentTarget.style.borderColor = '#CC0000';
                    }
                  }}
                >
                  {checking ? 'CHECKING...' : 'CHECK FOR UPDATES'}
                </button>
              </div>
            </div>

            {/* What's New Two-Column Changelog with Inset Panels */}
            <div style={{
              paddingTop: 16,
              borderTop: '1px solid rgba(255, 255, 255, 0.05)',
              display: 'grid',
              gridTemplateColumns: '1fr 1fr',
              gap: 14,
            }}>
              <div style={{
                background: 'linear-gradient(180deg, rgba(255, 255, 255, 0.025) 0%, rgba(255, 255, 255, 0.006) 100%), #060608',
                border: '1px solid rgba(255, 255, 255, 0.07)',
                borderTop: '2px solid #CC0000',
                borderRadius: 6,
                padding: '14px 16px',
                boxShadow: 'inset 0 1px 0 rgba(255, 255, 255, 0.04), 0 4px 14px rgba(0, 0, 0, 0.35)',
              }}>
                <div style={{ fontSize: 11, fontFamily: 'var(--ag-font-mono)', color: '#FFFFFF', letterSpacing: '0.08em', fontWeight: 800, marginBottom: 8 }}>
                  PROBLEMS FIXED
                </div>
                <div style={{ fontSize: 12, color: '#848884', lineHeight: '1.6', display: 'flex', flexDirection: 'column', gap: 6, fontWeight: 600 }}>
                  <div>• Filtered out non-game launcher utilities (Epic Online Services, Redistributables) from auto-detection.</div>
                  <div>• Eliminated phantom test-game detection and enforced authentic store installation receipts.</div>
                  <div>• Removed brittle game-specific hardcoding in favor of dynamic heuristic depth extraction.</div>
                </div>
              </div>
              <div style={{
                background: 'linear-gradient(180deg, rgba(255, 255, 255, 0.025) 0%, rgba(255, 255, 255, 0.006) 100%), #060608',
                border: '1px solid rgba(255, 255, 255, 0.07)',
                borderTop: '2px solid #CC0000',
                borderRadius: 6,
                padding: '14px 16px',
                boxShadow: 'inset 0 1px 0 rgba(255, 255, 255, 0.04), 0 4px 14px rgba(0, 0, 0, 0.35)',
              }}>
                <div style={{ fontSize: 11, fontFamily: 'var(--ag-font-mono)', color: '#FFFFFF', letterSpacing: '0.08em', fontWeight: 800, marginBottom: 8 }}>
                  NEW CAPABILITIES
                </div>
                <div style={{ fontSize: 12, color: '#848884', lineHeight: '1.6', display: 'flex', flexDirection: 'column', gap: 6, fontWeight: 600 }}>
                  <div>• <strong style={{ color: '#FFF', fontWeight: 800 }}>Pure Solid Black UI:</strong> Zero background grid lines and removed CRT scanlines for line-free clarity.</div>
                  <div>• <strong style={{ color: '#FFF', fontWeight: 800 }}>GPU Disocclusion Fill:</strong> Sub-1.5ms compute shader edge inpainting for occluded stereo pixels.</div>
                  <div>• <strong style={{ color: '#FFF', fontWeight: 800 }}>Discord Community CTA:</strong> One-click verified community server integration.</div>
                </div>
              </div>
            </div>

          </div>
        </div>

        {/* ========================================================= */}
        {/* 2. DISPLAY & STEREO PROJECTION */}
        {/* ========================================================= */}
        <div className="settings-item-enter stagger-2" style={{ marginBottom: 32 }}>
          {sectionLabel(
            'DISPLAY & STEREO PROJECTION', 
            'Stereoscopic viewport calibration, color gamma, and depth buffers',
            <button
              onClick={handleResetDefaults}
              style={{
                background: 'rgba(204, 0, 0, 0.06)',
                border: '1px solid rgba(204, 0, 0, 0.35)',
                boxShadow: 'inset 0 1px 0 rgba(255, 255, 255, 0.05)',
                color: 'var(--ag-accent)',
                padding: '6px 14px',
                borderRadius: 4,
                fontSize: 11,
                fontFamily: 'var(--ag-font-display)',
                letterSpacing: '0.06em',
                fontWeight: 700,
                cursor: 'pointer',
                transition: 'all 0.2s ease',
                flexShrink: 0
              }}
              onMouseEnter={e => { 
                e.currentTarget.style.background = 'rgba(204, 0, 0, 0.14)'; 
                e.currentTarget.style.borderColor = 'rgba(204, 0, 0, 0.55)'; 
              }}
              onMouseLeave={e => { 
                e.currentTarget.style.background = 'rgba(204, 0, 0, 0.06)'; 
                e.currentTarget.style.borderColor = 'rgba(204, 0, 0, 0.35)'; 
              }}
            >
              RESET DEFAULTS
            </button>
          )}

          <div className="settings-card" style={{ padding: '6px 18px' }}>
            <div className="setting-row">
              <div className="setting-label">
                <span className="title">Match Headset Resolution</span>
                <span className="desc">Render game at native OpenXR HMD recommended per-eye resolution for zero pixel blur</span>
              </div>
              <Toggle
                value={globalConfig.useRecommendedResolution}
                onToggle={() => saveGlobalConfig({ ...globalConfig, useRecommendedResolution: !globalConfig.useRecommendedResolution })}
              />
            </div>

            <div className="setting-row">
              <div className="setting-label">
                <span className="title">sRGB Color Correction Pass</span>
                <span className="desc">Linear-to-sRGB shader pass preventing washed out or milky colors on OLED and LCD lenses</span>
              </div>
              <Toggle
                value={globalConfig.srgbCorrection}
                onToggle={() => saveGlobalConfig({ ...globalConfig, srgbCorrection: !globalConfig.srgbCorrection })}
              />
            </div>

            <div className="setting-row">
              <div className="setting-label">
                <span className="title">Depth Buffer Submission</span>
                <span className="desc">Transmit depth texture to OpenXR runtime for SpaceWarp &amp; Asynchronous Timewarp reprojection</span>
              </div>
              <Toggle
                value={globalConfig.depthSubmission}
                onToggle={() => saveGlobalConfig({ ...globalConfig, depthSubmission: !globalConfig.depthSubmission })}
              />
            </div>

            <div className="setting-row">
              <div className="setting-label">
                <span className="title">Stereo Disocclusion Fill</span>
                <span className="desc">Bilateral edge inpainting for occluded stereo pixels on the compute queue (&lt;1.5ms)</span>
              </div>
              <Toggle
                value={globalConfig.aiInpainting ?? true}
                onToggle={() => saveGlobalConfig({ ...globalConfig, aiInpainting: !(globalConfig.aiInpainting ?? true) })}
              />
            </div>

            <div className="setting-row" style={{ borderBottom: 'none' }}>
              <div className="setting-label">
                <span className="title">In-Headset Performance HUD</span>
                <span className="desc">Display in-game real-time VR frametime counter, FPS, and jitter metrics overlay inside headset</span>
              </div>
              <Toggle
                value={globalConfig.performanceOverlay ?? false}
                onToggle={() => saveGlobalConfig({ ...globalConfig, performanceOverlay: !(globalConfig.performanceOverlay ?? false) })}
              />
            </div>
          </div>
        </div>

        {/* ========================================================= */}
        {/* 3. INPUT & CONTROLLER TRACKING */}
        {/* ========================================================= */}
        <div className="settings-item-enter stagger-3" style={{ marginBottom: 32 }}>
          {sectionLabel('INPUT & CONTROLLER TRACKING', '6DOF controller polling, process watcher, and aim multipliers')}

          <div className="settings-card" style={{ padding: '6px 18px' }}>
            <div className="setting-row">
              <div className="setting-label">
                <span className="title">Raw 6DOF Input Mode</span>
                <span className="desc">Direct motion controller vector polling bypassing simulated Windows mouse events</span>
              </div>
              <Toggle
                value={globalConfig.rawInputMode}
                onToggle={() => saveGlobalConfig({ ...globalConfig, rawInputMode: !globalConfig.rawInputMode })}
              />
            </div>

            <div className="setting-row">
              <div className="setting-label">
                <span className="title">Auto-Inject on Game Launch</span>
                <span className="desc">Background process scanner automatically deploys vrinject.dll when target game starts</span>
              </div>
              <Toggle
                value={globalConfig.autoInjectOnLaunch}
                onToggle={() => saveGlobalConfig({ ...globalConfig, autoInjectOnLaunch: !globalConfig.autoInjectOnLaunch })}
              />
            </div>

            <div className="setting-row">
              <div className="setting-label">
                <span className="title">Haptic Rumble Passthrough</span>
                <span className="desc">Translate in-game vibration signals to OpenXR VR touch controller haptic actuators</span>
              </div>
              <Toggle
                value={globalConfig.hapticFeedback ?? true}
                onToggle={() => saveGlobalConfig({ ...globalConfig, hapticFeedback: !(globalConfig.hapticFeedback ?? true) })}
              />
            </div>

            {/* Motion Aim Sensitivity Slider Panel */}
            <div style={{
              background: 'rgba(255, 255, 255, 0.015)',
              border: '1px solid rgba(255, 255, 255, 0.05)',
              borderRadius: 6,
              padding: '14px 16px',
              margin: '8px 0 10px 0',
              display: 'flex',
              flexDirection: 'column',
              gap: 12
            }}>
              <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
                <div className="setting-label">
                  <span className="title">Motion Aim Sensitivity</span>
                  <span className="desc">Head-tracking rotation multiplier for 6DOF precision aiming</span>
                </div>
                <div style={{ display: 'flex', alignItems: 'center', gap: 12 }}>
                  <button
                    onClick={() => saveGlobalConfig({ ...globalConfig, motionAimSensitivity: 1.0 })}
                    style={{
                      background: 'rgba(255, 255, 255, 0.03)',
                      border: '1px solid rgba(255, 255, 255, 0.1)',
                      color: 'var(--ag-text-muted)',
                      borderRadius: 3,
                      padding: '3px 9px',
                      fontFamily: 'var(--ag-font-mono)',
                      fontSize: 10,
                      cursor: 'pointer',
                      transition: 'all 0.15s ease',
                    }}
                    onMouseEnter={e => { e.currentTarget.style.borderColor = 'rgba(255, 255, 255, 0.25)'; }}
                    onMouseLeave={e => { e.currentTarget.style.borderColor = 'rgba(255, 255, 255, 0.1)'; }}
                  >
                    RESET 1.0x
                  </button>
                  <span style={{ fontFamily: 'var(--ag-font-mono)', color: 'var(--ag-accent)', fontSize: 13, fontWeight: 700 }}>
                    {globalConfig.motionAimSensitivity.toFixed(1)}x
                  </span>
                </div>
              </div>
              <input
                type="range"
                min="0.1"
                max="5.0"
                step="0.1"
                value={globalConfig.motionAimSensitivity}
                onChange={e => saveGlobalConfig({ ...globalConfig, motionAimSensitivity: parseFloat(e.target.value) })}
              />
            </div>
          </div>
        </div>

        {/* ========================================================= */}
        {/* 4. SYSTEM HEALTH & COMPATIBILITY DOCTOR */}
        {/* ========================================================= */}
        <div className="settings-item-enter stagger-3" style={{ marginBottom: 32 }}>
          {sectionLabel('SYSTEM HEALTH & COMPATIBILITY DOCTOR', 'Pre-flight runtime checks, dependency diagnostics & troubleshooting')}

          <div className="settings-card" style={{ padding: '20px 24px', display: 'flex', flexDirection: 'column', gap: 12 }}>
            <p style={{ color: 'var(--ag-text-dim)', fontSize: 12, lineHeight: '1.5', margin: 0, fontFamily: 'var(--ag-font-ui)' }}>
              Verify whether your PC has all required runtimes, active OpenXR runtimes, and engine dependencies installed to eliminate launch or injection failures.
            </p>

            <div style={{ display: 'flex', gap: 10, flexWrap: 'wrap' }}>
              <button
                type="button"
                onClick={handleCheckHealth}
                disabled={checkingHealth}
                style={{
                  background: '#CC0000',
                  border: '1px solid #CC0000',
                  color: '#FFFFFF',
                  borderRadius: 4,
                  padding: '7px 18px',
                  fontFamily: 'var(--ag-font-display)',
                  fontSize: 11.5,
                  letterSpacing: '0.08em',
                  fontWeight: 800,
                  cursor: checkingHealth ? 'wait' : 'pointer',
                  opacity: checkingHealth ? 0.6 : 1,
                  transition: 'all 0.2s ease',
                }}
                onMouseEnter={e => {
                  if (!checkingHealth) {
                    e.currentTarget.style.background = '#E60000';
                    e.currentTarget.style.borderColor = '#FF1A1A';
                  }
                }}
                onMouseLeave={e => {
                  if (!checkingHealth) {
                    e.currentTarget.style.background = '#CC0000';
                    e.currentTarget.style.borderColor = '#CC0000';
                  }
                }}
              >
                {checkingHealth ? 'CHECKING HEALTH...' : 'RUN HEALTH CHECK'}
              </button>

              <button
                type="button"
                onClick={handleExportZip}
                disabled={exportingZip}
                style={{
                  background: 'rgba(255, 255, 255, 0.035)',
                  border: '1px solid #383A44',
                  color: 'var(--ag-text-primary)',
                  borderRadius: 4,
                  padding: '7px 18px',
                  fontFamily: 'var(--ag-font-display)',
                  fontSize: 11.5,
                  letterSpacing: '0.08em',
                  fontWeight: 600,
                  cursor: exportingZip ? 'wait' : 'pointer',
                  opacity: exportingZip ? 0.6 : 1,
                  transition: 'all 0.2s ease',
                }}
                onMouseEnter={e => {
                  if (!exportingZip) {
                    e.currentTarget.style.borderColor = '#4A4D5C';
                    e.currentTarget.style.background = 'rgba(255, 255, 255, 0.07)';
                  }
                }}
                onMouseLeave={e => {
                  if (!exportingZip) {
                    e.currentTarget.style.borderColor = '#383A44';
                    e.currentTarget.style.background = 'rgba(255, 255, 255, 0.035)';
                  }
                }}
              >
                {exportingZip ? 'PACKAGING ZIP...' : 'EXPORT DIAGNOSTIC BUNDLE (.ZIP)'}
              </button>
            </div>

            {zipMessage && (
              <div style={{ color: '#FFFFFF', fontSize: 11, fontFamily: 'var(--ag-font-mono)', marginTop: 2 }}>
                ✓ {zipMessage}
              </div>
            )}

            {/* Health Report Results List */}
            {healthReport && (
              <div style={{
                marginTop: 6,
                display: 'flex',
                flexDirection: 'column',
                gap: 8,
                borderTop: '1px solid rgba(255, 255, 255, 0.06)',
                paddingTop: 12
              }}>
                <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', marginBottom: 2 }}>
                  <span style={{ fontSize: 11, fontFamily: 'var(--ag-font-mono)', color: '#FFFFFF', letterSpacing: '0.06em', fontWeight: 700 }}>
                    OVERALL DIAGNOSTIC STATUS
                  </span>
                  <span style={{
                    color: healthReport.overall === 'error' ? '#FF4D4D' : healthReport.overall === 'warning' ? '#FFB800' : '#FFFFFF',
                    fontSize: 10,
                    fontFamily: 'var(--ag-font-mono)',
                    fontWeight: 700,
                    background: 'rgba(255, 255, 255, 0.04)',
                    padding: '2px 8px',
                    borderRadius: 4,
                    border: '1px solid #333'
                  }}>
                    {healthReport.overall === 'healthy' ? 'ALL SYSTEMS OPERATIONAL' : 'ACTION RECOMMENDED'}
                  </span>
                </div>

                {healthReport.checks.map(item => (
                  <div
                    key={item.id}
                    style={{
                      display: 'flex',
                      flexDirection: 'column',
                      gap: 4,
                      padding: '10px 12px',
                      background: 'rgba(255, 255, 255, 0.015)',
                      borderRadius: 6,
                      border: item.status === 'ok' ? '1px solid rgba(255, 255, 255, 0.15)' : '1px solid rgba(255, 77, 77, 0.3)'
                    }}
                  >
                    <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between' }}>
                      <span style={{ color: '#FFF', fontSize: 11.5, fontWeight: 700, fontFamily: 'var(--ag-font-ui)' }}>
                        {item.status === 'ok' ? '✓ ' : '! '} {item.name}
                      </span>
                      <span style={{
                        color: item.status === 'ok' ? '#FFFFFF' : '#FF4D4D',
                        fontSize: 9.5,
                        fontFamily: 'var(--ag-font-mono)',
                        fontWeight: 700
                      }}>
                        {item.status.toUpperCase()}
                      </span>
                    </div>
                    <div style={{ color: '#848884', fontSize: 11, fontFamily: 'var(--ag-font-mono)' }}>
                      {item.message}
                    </div>
                    {item.fixAction && (
                      <div style={{ marginTop: 4 }}>
                        <button
                          type="button"
                          onClick={() => handleApplyFix(item.fixAction!.actionId)}
                          style={{
                            padding: '4px 12px',
                            borderRadius: 4,
                            background: 'rgba(255, 77, 77, 0.12)',
                            border: '1px solid #CC0000',
                            color: '#FF6666',
                            fontSize: 10,
                            fontFamily: 'var(--ag-font-mono)',
                            fontWeight: 700,
                            cursor: 'pointer'
                          }}
                        >
                          APPLY FIX: {item.fixAction.label}
                        </button>
                      </div>
                    )}
                  </div>
                ))}
              </div>
            )}
          </div>
        </div>

        {/* ========================================================= */}
        {/* 5. PRIVACY & DIAGNOSTIC PREFERENCES */}
        {/* ========================================================= */}
        <div className="settings-item-enter stagger-4" style={{ marginBottom: 32 }}>
          {sectionLabel('PRIVACY & DIAGNOSTICS', 'Crash reporting, telemetry consent, and data retention choices')}

          <div className="settings-card" style={{ padding: '6px 18px' }}>
            <div className="setting-row">
              <div className="setting-label">
                <span className="title">Automatic Diagnostic & Crash Reporting</span>
                <span className="desc">
                  Transmit sanitized error reports and GPU runtime environment specs to engineers upon crash. All usernames, directory paths, and IP addresses are scrubbed locally. Disabled by default.
                </span>
              </div>
              <Toggle
                value={globalConfig.telemetryOptIn ?? false}
                onToggle={() => saveGlobalConfig({ ...globalConfig, telemetryOptIn: !(globalConfig.telemetryOptIn ?? false) })}
              />
            </div>
          </div>
        </div>

        {/* ========================================================= */}
        {/* 6. HARDWARE & RUNTIME TELEMETRY (4-Cell Bento Grid) */}
        {/* ========================================================= */}
        <div className="settings-item-enter stagger-5" style={{ marginBottom: 36 }}>
          {sectionLabel('HARDWARE & RUNTIME TELEMETRY', 'Active compositor environment and graphics injection status')}

          <div style={{
            display: 'grid',
            gridTemplateColumns: '1fr 1fr',
            gap: 12,
          }}>
            <div style={{
              background: 'linear-gradient(180deg, rgba(255, 255, 255, 0.025) 0%, rgba(255, 255, 255, 0.006) 100%), #060608',
              border: '1px solid rgba(255, 255, 255, 0.07)',
              borderTop: '2px solid #CC0000',
              borderRadius: 6,
              padding: '18px 20px',
              boxShadow: 'inset 0 1px 0 rgba(255, 255, 255, 0.05), 0 4px 14px rgba(0, 0, 0, 0.35)',
              display: 'flex',
              flexDirection: 'column',
              gap: 4
            }}>
              <div style={{ color: '#848884', fontSize: 10, fontFamily: 'var(--ag-font-mono)', letterSpacing: '0.08em', fontWeight: 600 }}>
                OPENXR RUNTIME
              </div>
              <div style={{ color: vrStatus.connected ? '#FFF' : 'rgba(255, 255, 255, 0.75)', fontSize: 15.5, fontFamily: 'var(--ag-font-display)', fontWeight: 800, letterSpacing: '0.03em', marginTop: 1 }}>
                {vrStatus.runtime || 'OpenXR 1.0 Runtime'}
              </div>
              <div style={{ color: '#848884', fontSize: 12, fontFamily: 'var(--ag-font-ui)', lineHeight: '1.4', marginTop: 2 }}>
                {vrStatus.connected ? 'Active System Compositor Connected' : 'SteamVR · Quest Link · Virtual Desktop'}
              </div>
            </div>

            <div style={{
              background: 'linear-gradient(180deg, rgba(255, 255, 255, 0.025) 0%, rgba(255, 255, 255, 0.006) 100%), #060608',
              border: '1px solid rgba(255, 255, 255, 0.07)',
              borderTop: '2px solid #CC0000',
              borderRadius: 6,
              padding: '18px 20px',
              boxShadow: 'inset 0 1px 0 rgba(255, 255, 255, 0.05), 0 4px 14px rgba(0, 0, 0, 0.35)',
              display: 'flex',
              flexDirection: 'column',
              gap: 4
            }}>
              <div style={{ color: '#848884', fontSize: 10, fontFamily: 'var(--ag-font-mono)', letterSpacing: '0.08em', fontWeight: 600 }}>
                DETECTED HEADSET
              </div>
              <div style={{ color: vrStatus.connected ? '#FFF' : 'var(--ag-text-muted)', fontSize: 15.5, fontFamily: 'var(--ag-font-display)', fontWeight: 800, letterSpacing: '0.03em', marginTop: 1 }}>
                {vrStatus.connected ? vrStatus.headset : 'No VR Connected'}
              </div>
              <div style={{ color: '#848884', fontSize: 12, fontFamily: 'var(--ag-font-ui)', lineHeight: '1.4', marginTop: 2 }}>
                {vrStatus.connected ? `${vrStatus.refreshRate} Hz Target Refresh Rate` : 'Connect an OpenXR or SteamVR headset'}
              </div>
            </div>

            <div style={{
              background: 'linear-gradient(180deg, rgba(255, 255, 255, 0.025) 0%, rgba(255, 255, 255, 0.006) 100%), #060608',
              border: '1px solid rgba(255, 255, 255, 0.07)',
              borderTop: '2px solid #CC0000',
              borderRadius: 6,
              padding: '18px 20px',
              boxShadow: 'inset 0 1px 0 rgba(255, 255, 255, 0.05), 0 4px 14px rgba(0, 0, 0, 0.35)',
              display: 'flex',
              flexDirection: 'column',
              gap: 4
            }}>
              <div style={{ color: '#848884', fontSize: 10, fontFamily: 'var(--ag-font-mono)', letterSpacing: '0.08em', fontWeight: 600 }}>
                GRAPHICS HOOKS
              </div>
              <div style={{ color: '#FFF', fontSize: 15.5, fontFamily: 'var(--ag-font-display)', fontWeight: 800, letterSpacing: '0.03em', marginTop: 1 }}>
                DX11 · DX12 · Vulkan
              </div>
              <div style={{ color: '#848884', fontSize: 12, fontFamily: 'var(--ag-font-ui)', lineHeight: '1.4', marginTop: 2 }}>
                Low-Latency VTable Swapchain &amp; CommandQueue Detours
              </div>
            </div>

            <div style={{
              background: 'linear-gradient(180deg, rgba(255, 255, 255, 0.025) 0%, rgba(255, 255, 255, 0.006) 100%), #060608',
              border: '1px solid rgba(255, 255, 255, 0.07)',
              borderTop: '2px solid #CC0000',
              borderRadius: 6,
              padding: '18px 20px',
              boxShadow: 'inset 0 1px 0 rgba(255, 255, 255, 0.05), 0 4px 14px rgba(0, 0, 0, 0.35)',
              display: 'flex',
              flexDirection: 'column',
              gap: 4
            }}>
              <div style={{ color: '#848884', fontSize: 10, fontFamily: 'var(--ag-font-mono)', letterSpacing: '0.08em', fontWeight: 600 }}>
                DISOCCLUSION FILL
              </div>
              <div style={{ color: '#FFF', fontSize: 15.5, fontFamily: 'var(--ag-font-display)', fontWeight: 800, letterSpacing: '0.03em', marginTop: 1 }}>
                HLSL Compute Shaders
              </div>
              <div style={{ color: '#848884', fontSize: 12, fontFamily: 'var(--ag-font-ui)', lineHeight: '1.4', marginTop: 2 }}>
                Asynchronous compute queue bilateral edge reconstruction
              </div>
            </div>
          </div>
        </div>

      </div>

      <ConfirmModal
        isOpen={resetModalOpen}
        title="RESET DISPLAY DEFAULTS"
        description={"Are you sure you want to restore display and stereoscopic projection settings to factory defaults?\n\nThis will reset recommended resolution, sRGB tonemapping, depth submission, and disocclusion fill to factory defaults."}
        confirmText="RESET DEFAULTS"
        cancelText="CANCEL"
        variant="danger"
        onConfirm={confirmResetDefaults}
        onCancel={() => setResetModalOpen(false)}
      />
    </div>
  );
}
