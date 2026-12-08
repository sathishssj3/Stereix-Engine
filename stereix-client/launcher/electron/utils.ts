import { app } from 'electron';
import type { IpcMainEvent, IpcMainInvokeEvent } from 'electron';
import * as path from 'path';
import * as fs from 'fs';
import { VRConfig } from '../src/types';

export const gamePathsMap: Record<string, string> = Object.create(null);
export const gameExeMap: Record<string, string> = Object.create(null);

const FORBIDDEN_GAME_IDS = new Set([
  '.',
  '..',
  '__proto__',
  'constructor',
  'prototype',
  'tostring',
  'valueof',
  'hasownproperty',
]);

export function assertTrustedIpcSender(event: IpcMainInvokeEvent | IpcMainEvent): void {
  const senderUrl = event.senderFrame?.url || event.sender.getURL();

  if (app.isPackaged) {
    if (!senderUrl.startsWith('stereix://app/') && !senderUrl.startsWith('nexvr://app/')) {
      throw new Error('Rejected IPC from an untrusted frame');
    }
    return;
  }

  const devServerUrl = process.env.VITE_DEV_SERVER_URL;
  if (!devServerUrl) throw new Error('Development server URL is not configured');

  const sender = new URL(senderUrl);
  const allowed = new URL(devServerUrl);
  if (sender.origin !== allowed.origin) {
    throw new Error('Rejected IPC from an untrusted development origin');
  }
}

export function validateGameId(id: unknown): string {
  if (typeof id !== 'string') throw new Error('Invalid gameId type');
  if (!/^[a-zA-Z0-9_.-]+$/.test(id)) throw new Error('gameId contains invalid characters');
  if (id.length > 128) throw new Error('gameId too long');
  if (id.includes('..') || id.startsWith('.') || id.endsWith('.') || FORBIDDEN_GAME_IDS.has(id.toLowerCase())) {
    throw new Error('gameId contains forbidden path or prototype key');
  }
  return id;
}

export function validateConfig(cfg: unknown): VRConfig {
  if (typeof cfg !== 'object' || cfg === null) throw new Error('Invalid config');
  const c = cfg as Record<string, unknown>;
  const sens = Number(c.motionAimSensitivity);
  if (!Number.isFinite(sens) || sens < 0.1 || sens > 10.0) throw new Error('motionAimSensitivity out of range');
  const res: VRConfig = {
    motionAimSensitivity: sens,
    useRecommendedResolution: Boolean(c.useRecommendedResolution),
    srgbCorrection: Boolean(c.srgbCorrection),
    depthSubmission: Boolean(c.depthSubmission),
    rawInputMode: Boolean(c.rawInputMode),
    autoInjectOnLaunch: Boolean(c.autoInjectOnLaunch),
  };
  if (typeof c.engine === 'string') res.engine = c.engine.slice(0, 64);
  if (typeof c.api === 'string') res.api = c.api.slice(0, 32);
  if (typeof c.reverseZ === 'boolean') res.reverseZ = c.reverseZ;
  if (typeof c.rowMajorMatrices === 'boolean') res.rowMajorMatrices = c.rowMajorMatrices;
  if (typeof c.matrixPrecision === 'string') res.matrixPrecision = c.matrixPrecision.slice(0, 32);
  if (c.contrast !== undefined && Number.isFinite(Number(c.contrast))) res.contrast = Math.max(0.5, Math.min(2.0, Number(c.contrast)));
  if (c.saturation !== undefined && Number.isFinite(Number(c.saturation))) res.saturation = Math.max(0.5, Math.min(2.0, Number(c.saturation)));
  if (c.brightness !== undefined && Number.isFinite(Number(c.brightness))) res.brightness = Math.max(0.5, Math.min(2.0, Number(c.brightness)));
  if (typeof c.performanceOverlay === 'boolean') res.performanceOverlay = c.performanceOverlay;
  if (typeof c.hapticFeedback === 'boolean') res.hapticFeedback = c.hapticFeedback;
  if (typeof c.aiInpainting === 'boolean') res.aiInpainting = c.aiInpainting;
  if (typeof c.telemetryOptIn === 'boolean') res.telemetryOptIn = c.telemetryOptIn;
  if (c.convergence !== undefined && Number.isFinite(Number(c.convergence))) {
    res.convergence = Math.max(0.2, Math.min(50.0, Number(c.convergence)));
  }
  if (c.ipd !== undefined && Number.isFinite(Number(c.ipd))) {
    res.ipd = Math.max(0.045, Math.min(0.085, Number(c.ipd)));
  }
  if (typeof c.forceCinemaMode === 'boolean') res.forceCinemaMode = c.forceCinemaMode;
  if (c.theaterDistance !== undefined && Number.isFinite(Number(c.theaterDistance))) {
    res.theaterDistance = Math.max(1.0, Math.min(20.0, Number(c.theaterDistance)));
  }
  if (typeof c.stereoModePreference === 'string') {
    const allowedModes = new Set(['Auto', 'NativeDualEye', 'AER', 'OSR', 'DepthReproj', 'MonoTheater']);
    res.stereoModePreference = allowedModes.has(c.stereoModePreference) ? c.stereoModePreference : 'Auto';
  }
  if (c.targetRefreshHz !== undefined && Number.isFinite(Number(c.targetRefreshHz))) {
    res.targetRefreshHz = Math.max(60, Math.min(144, Math.round(Number(c.targetRefreshHz))));
  }
  if (typeof c.showVrHud === 'boolean') res.showVrHud = c.showVrHud;
  if (typeof c.hideOriginalHud === 'boolean') res.hideOriginalHud = c.hideOriginalHud;
  if (c.hudScale !== undefined && Number.isFinite(Number(c.hudScale))) {
    res.hudScale = Math.max(0.5, Math.min(2.0, Number(c.hudScale)));
  }
  if (c.hudOpacity !== undefined && Number.isFinite(Number(c.hudOpacity))) {
    res.hudOpacity = Math.max(0.1, Math.min(1.0, Number(c.hudOpacity)));
  }
  if (c.hudYawDeadzoneDeg !== undefined && Number.isFinite(Number(c.hudYawDeadzoneDeg))) {
    res.hudYawDeadzoneDeg = Math.max(8.0, Math.min(90.0, Number(c.hudYawDeadzoneDeg)));
  }
  if (typeof c.autoTheaterMode === 'boolean') res.autoTheaterMode = c.autoTheaterMode;
  if (c.vrRenderWidth !== undefined && Number.isFinite(Number(c.vrRenderWidth))) {
    const rawW = Math.round(Number(c.vrRenderWidth));
    res.vrRenderWidth = rawW <= 0 ? 0 : Math.floor(Math.max(640, Math.min(4096, rawW)) / 8) * 8;
  }
  if (c.vrRenderHeight !== undefined && Number.isFinite(Number(c.vrRenderHeight))) {
    const rawH = Math.round(Number(c.vrRenderHeight));
    res.vrRenderHeight = rawH <= 0 ? 0 : Math.floor(Math.max(640, Math.min(4096, rawH)) / 8) * 8;
  }
  if (typeof c.blockAltEnterFullscreen === 'boolean') res.blockAltEnterFullscreen = c.blockAltEnterFullscreen;
  if (c.fppHeadBobScale !== undefined && Number.isFinite(Number(c.fppHeadBobScale))) {
    res.fppHeadBobScale = Math.max(0.0, Math.min(1.0, Number(c.fppHeadBobScale)));
  }
  if (typeof c.autoDisableHostilePostFx === 'boolean') res.autoDisableHostilePostFx = c.autoDisableHostilePostFx;
  if (c.sharpenStrength !== undefined && Number.isFinite(Number(c.sharpenStrength))) {
    res.sharpenStrength = Math.max(0.0, Math.min(1.0, Number(c.sharpenStrength)));
  }
  if (typeof c.enableHandInteraction === 'boolean') res.enableHandInteraction = c.enableHandInteraction;
  if (typeof c.handInteractionControllerFallback === 'boolean') res.handInteractionControllerFallback = c.handInteractionControllerFallback;
  if (typeof c.handInteractionAllowInputActivateFallback === 'boolean') res.handInteractionAllowInputActivateFallback = c.handInteractionAllowInputActivateFallback;
  if (typeof c.seatedMode === 'boolean') res.seatedMode = c.seatedMode;
  if (typeof c.enableDredDiagnostics === 'boolean') res.enableDredDiagnostics = c.enableDredDiagnostics;
  if (typeof c.enableLayer2Adapter === 'boolean') res.enableLayer2Adapter = c.enableLayer2Adapter;
  if (typeof c.allowSyntheticFppViewmodel === 'boolean') res.allowSyntheticFppViewmodel = c.allowSyntheticFppViewmodel;
  if (typeof c.thirdPersonObstructionCleared === 'boolean') res.thirdPersonObstructionCleared = c.thirdPersonObstructionCleared;
  if (typeof c.readOnlyCameraDiscovery === 'boolean') res.readOnlyCameraDiscovery = c.readOnlyCameraDiscovery;
  if (typeof c.enableStageTelemetry === 'boolean') res.enableStageTelemetry = c.enableStageTelemetry;
  if (typeof c.aiNotes === 'string') res.aiNotes = c.aiNotes.slice(0, 2000);
  return res;
}

export function safeGamePath(installPath: string, filename: string): string {
  if (/[\/\\:*?"<>|]/.test(filename)) throw new Error(`Invalid filename: ${filename}`);
  return resolveWithinRoot(installPath, filename);
}

export function resolveWithinRoot(rootPath: string, ...segments: string[]): string {
  const root = path.resolve(rootPath);
  const resolved = path.resolve(root, ...segments);
  const relative = path.relative(root, resolved);
  if (relative === '' || (!relative.startsWith(`..${path.sep}`) && relative !== '..' && !path.isAbsolute(relative))) {
    return resolved;
  }
  throw new Error('Path traversal detected');
}

export function canonicalExistingPath(inputPath: string, expected: 'file' | 'directory'): string {
  if (typeof inputPath !== 'string' || !path.isAbsolute(inputPath)) {
    throw new Error('Path must be absolute');
  }
  const canonical = fs.realpathSync.native(inputPath);
  const stat = fs.statSync(canonical);
  if (expected === 'file' ? !stat.isFile() : !stat.isDirectory()) {
    throw new Error(`Expected an existing ${expected}`);
  }
  return canonical;
}

export function sanitizeAcfString(val: string): string {
  return val.replace(/[^\x20-\x7E]/g, '').substring(0, 256);
}

export function validateSteamPath(p: string): boolean {
  try {
    const canonical = canonicalExistingPath(p, 'directory');
    return fs.existsSync(path.join(canonical, 'steam.exe'));
  } catch {
    return false;
  }
}

export const isIgnoredSoftware = (name: string): boolean => {
  const lower = name.toLowerCase().trim();
  return lower.includes('steamworks common redistributables') ||
         lower.includes('proton') ||
         lower.includes('linux runtime') ||
         lower.includes('dedicated server') ||
         lower.includes('soundtrack') ||
         lower.includes('steamvr') ||
         lower.includes('unreal engine') ||
         lower.includes('fab ue plugin') ||
         lower.includes('quixel bridge') ||
         lower.includes('twinmotion') ||
         lower === 'launcher' ||
         lower.includes('epic games launcher') ||
         lower.includes('epic online services') ||
         lower.includes('directxredist') ||
         lower.includes('redistributable') ||
         lower.includes('crashreportclient') ||
         lower.includes('eosbootstrapper');
};

