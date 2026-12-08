export type GraphicsAPI = 'DX11' | 'DX12' | 'Vulkan' | 'Unknown';
export type CompatStatus = 'verified' | 'beta' | 'new' | 'unknown';

export interface GameEntry {
  id:             string;
  name:           string;
  installPath:    string;
  executablePath: string;
  sizeGB:         number;
  api:            GraphicsAPI;
  compat:         CompatStatus;
  hasInjector:    boolean;
  hasAntiCheat?:  boolean;
  antiCheatName?: string;
  iconBase64?:    string;
}

export interface UpdateStatus {
  checking: boolean;
  hasUpdate: boolean;
  updated: boolean;
  version: string;
  previousVersion?: string | null;
  canRollback?: boolean;
  changelog?: string;
  features?: string[];
  fixes?: string[];
  error?: string;
}

export interface VRConfig {
  motionAimSensitivity:    number;   // 0.1–10.0, default 1.0
  useRecommendedResolution: boolean; // default true
  srgbCorrection:          boolean;  // default true
  depthSubmission:         boolean;  // default false
  rawInputMode:            boolean;  // default true
  autoInjectOnLaunch:      boolean;  // default true
  telemetryOptIn?:         boolean;  // default false (Privacy by default: explicit opt-in required for automated diagnostics)
  engine?:                 string;
  api?:                    string;
  reverseZ?:               boolean;
  rowMajorMatrices?:       boolean;
  matrixPrecision?:        string;
  contrast?:               number;
  saturation?:             number;
  brightness?:             number;
  performanceOverlay?:     boolean;
  hapticFeedback?:         boolean;
  aiInpainting?:           boolean;
  convergence?:            number;
  ipd?:                    number;
  forceCinemaMode?:        boolean;
  theaterDistance?:        number;
  stereoModePreference?:   string;
  targetRefreshHz?:        number;
  showVrHud?:              boolean;
  hideOriginalHud?:        boolean;
  hudScale?:               number;
  hudOpacity?:             number;
  hudYawDeadzoneDeg?:      number;
  autoTheaterMode?:        boolean;
  vrRenderWidth?:            number;
  vrRenderHeight?:           number;
  blockAltEnterFullscreen?:  boolean;
  fppHeadBobScale?:          number;
  autoDisableHostilePostFx?: boolean;
  sharpenStrength?:          number;
  enableHandInteraction?:                   boolean;
  handInteractionControllerFallback?:       boolean;
  handInteractionAllowInputActivateFallback?: boolean;
  fallbackToOriginalHud?:      boolean;
  peripheralHudAdaptation?:    boolean;
  hudVerticalOffset?:          number;
  hudHorizontalOffset?:        number;
  hudBrightnessCap?:           number;
  hudFadeInSec?:               number;
  hudFadeOutSec?:              number;
  combatHudEnabled?:           boolean;
  survivalHudEnabled?:         boolean;
  currencyHudEnabled?:         boolean;
  subtitlesEnabled?:           boolean;
  subtitleDistance?:           number;
  subtitleScale?:              number;
  subtitleVerticalOffset?:     number;
  subtitleCurvature?:          number;
  subtitlePersistenceSec?:     number;
  objectivesEnabled?:          boolean;
  objectiveDistance?:          number;
  objectiveScale?:             number;
  objectiveHorizontalOffset?:  number;
  objectiveVerticalOffset?:    number;
  objectivePersistenceSec?:    number;
  tutorialModalEnabled?:       boolean;
  tutorialModalDistance?:      number;
  tutorialModalScale?:         number;
  tutorialModalVerticalOffset?: number;
  tutorialModalCurvature?:     number;
  seatedMode?:                    boolean;
  enableDredDiagnostics?:         boolean;
  enableLayer2Adapter?:           boolean;
  allowSyntheticFppViewmodel?:    boolean;
  thirdPersonObstructionCleared?: boolean;
  readOnlyCameraDiscovery?:       boolean;
  enableStageTelemetry?:          boolean;
  aiNotes?:                       string;
}

export interface VRStatus {
  connected:   boolean;
  runtime:     string;
  headset:     string;
  refreshRate: number;
}

export interface InjectResult {
  success:   boolean;
  message:   string;
  pid?:      number;
  cancelled?: boolean;
}

export interface ScanResult {
  active: GameEntry[];
  waiting: GameEntry[];
}

export interface SystemCheckItem {
  id: string;
  name: string;
  status: 'ok' | 'warning' | 'error';
  message: string;
  fixAction?: {
    label: string;
    actionId: string;
    url?: string;
  };
}

export interface SystemHealthReport {
  overall: 'healthy' | 'warning' | 'error';
  os: string;
  build: number;
  gpu: string;
  checks: SystemCheckItem[];
  timestamp: string;
}

export interface AIProfileResponse {
  profile: VRConfig & { id: string; name: string; aiNotes?: string };
  source: 'local_ai' | 'cloud' | 'local_fallback';
  reasoning?: string;
}

export interface SafeModeSummary {
  buildKey: string;
  gameId: string;
  safeModeActive: boolean;
  safeModeReason: string;
  maxStrikeCount: number;
  strikesByFeature: Record<string, number>;
  consecutiveCleanSessions: number;
  recoveredFromCorruption?: boolean;
}

export interface OpenXrApiLayerInfo {
  name: string;
  apiVersion: string;
  implementationVersion: string;
  enabled: boolean;
  layerType: 'Implicit' | 'Explicit';
  manifestBasename: string;
}

export interface OpenXrProbeReport {
  schemaVersion: number;
  probedAtUtc: string;
  activeRuntimeSource: 'XR_RUNTIME_JSON' | 'Registry' | 'None';
  runtimeManifestBasename: string;
  runtime: {
    fileFormatVersion: string;
    runtimeName: string;
    libraryBasename: string;
    vendor: 'Oculus' | 'SteamVR' | 'VirtualDesktop' | 'WMR' | 'MetaSimulator' | 'Other' | 'Unknown';
  };
  apiLayers: OpenXrApiLayerInfo[];
  warnings: string[];
}

