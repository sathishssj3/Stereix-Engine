import * as fs from 'fs';
import * as path from 'path';
import type { IpcMainInvokeEvent } from 'electron';
import { computeBuildFingerprint } from './buildFingerprint';
import {
  SafeModeStore,
  SafeModeSummary,
} from './safeModeStore';
import { assertTrustedIpcSender, gameExeMap, validateGameId } from './utils';

export const FLIGHT_RECORDER_MAGIC = 0x53545846;
export const FLIGHT_RECORDER_VERSION = 1;
export const FLIGHT_RECORDER_BYTE_SIZE = 128;

export const CRASH_NTSTATUS_CODES: ReadonlySet<number> = new Set([
  0xc0000005, // STATUS_ACCESS_VIOLATION
  0xc0000409, // STATUS_STACK_BUFFER_OVERRUN
  0xc0000374, // STATUS_HEAP_CORRUPTION
  0xe06d7363, // MSVC C++ EH Exception
  0xc000001d, // STATUS_ILLEGAL_INSTRUCTION
]);

export const MANUAL_KILL_EXIT_CODES: ReadonlySet<number> = new Set([
  0x00000001, // Task Manager / TerminateProcess default exit code
  0x40010004, // DBG_TERMINATE_PROCESS
  0xc000013a, // STATUS_CONTROL_C_EXIT
]);

const FLIGHT_STAGE_NAMES: readonly string[] = [
  'None',
  'DllAttach',
  'BackgroundInit',
  'ConfigLoaded',
  'HooksInstalling',
  'HooksActive',
  'Running',
  'TeardownStart',
  'TeardownComplete',
  'InitError',
  'AntiCheatAbort',
  'VehHardwareFault',
];

export interface FlightRecorderSnapshot {
  pid: number;
  cleanDetach: boolean;
  processCreateTime100ns: string;
  lastStageCode: number;
  lastStage: string;
  failureStageCode: number;
  failureStage: string;
  stereoTier: number;
  adapterState: number;
  activeFeaturesMask: string;
  lastHardwareExceptionCode: number;
  lastHardwareExceptionHex: string;
  lastDeviceRemovedHr: number;
  lastFramePoseId: string;
  updatedAtUtcMs: number;
  sequence: number;
}

export interface ActiveSessionMarker {
  schemaVersion: number;
  gameId: string;
  buildKey: string;
  pid: number;
  processCreateTime100ns?: string;
  exeName: string;
  installPath: string;
  activeFeatures: string[];
  startedAtUtcMs: number;
  flightRecorderPath: string;
}

export type SessionExitClass =
  | 'clean_exit'
  | 'crash_ntstatus'
  | 'crash_minidump'
  | 'crash_breadcrumb'
  | 'init_crash_breadcrumb'
  | 'manual_kill'
  | 'unknown_exit';

export interface SessionExitInput {
  exitCode?: number | null;
  hasMatchingMinidump: boolean;
  flightRecord?: FlightRecorderSnapshot | null;
  expectedPid?: number;
  expectedCreateTime100ns?: string;
}

export interface SessionExitClassification {
  exitClass: SessionExitClass;
  countsAsStrike: boolean;
  reason: string;
  exitCodeHex?: string;
  lastStage?: string;
}

function stageName(code: number): string {
  return FLIGHT_STAGE_NAMES[code] || `Unknown(${code})`;
}

export function formatHex32(code: number): string {
  return '0x' + (code >>> 0).toString(16).toUpperCase().padStart(8, '0');
}

export function parseFlightRecorderBuffer(buf: Buffer): FlightRecorderSnapshot | null {
  if (!Buffer.isBuffer(buf) || buf.length < FLIGHT_RECORDER_BYTE_SIZE) {
    return null;
  }
  const magic = buf.readUInt32LE(0);
  const version = buf.readUInt32LE(4);
  if (magic !== FLIGHT_RECORDER_MAGIC || version !== FLIGHT_RECORDER_VERSION) {
    return null;
  }

  const lastStageCode = buf.readUInt32LE(24);
  const failureStageCode = buf.readUInt32LE(28);
  const hwEx = buf.readUInt32LE(48);

  return {
    pid: buf.readUInt32LE(8),
    cleanDetach: buf.readUInt32LE(12) === 1,
    processCreateTime100ns: buf.readBigUInt64LE(16).toString(),
    lastStageCode,
    lastStage: stageName(lastStageCode),
    failureStageCode,
    failureStage: stageName(failureStageCode),
    stereoTier: buf.readUInt32LE(32),
    adapterState: buf.readUInt32LE(36),
    activeFeaturesMask: '0x' + buf.readBigUInt64LE(40).toString(16),
    lastHardwareExceptionCode: hwEx,
    lastHardwareExceptionHex: hwEx !== 0 ? formatHex32(hwEx) : '',
    lastDeviceRemovedHr: buf.readInt32LE(52),
    lastFramePoseId: buf.readBigUInt64LE(56).toString(),
    updatedAtUtcMs: Number(buf.readBigUInt64LE(64)),
    sequence: buf.readUInt32LE(72),
  };
}

export function readFlightRecorderFile(filePath: string): FlightRecorderSnapshot | null {
  if (!filePath || !fs.existsSync(filePath)) {
    return null;
  }
  try {
    const buf = fs.readFileSync(filePath);
    return parseFlightRecorderBuffer(buf);
  } catch {
    return null;
  }
}

export function writeAtomicSessionMarker(markerPath: string, marker: ActiveSessionMarker): void {
  const dir = path.dirname(markerPath);
  fs.mkdirSync(dir, { recursive: true });
  const tmpPath = `${markerPath}.${process.pid}.tmp`;
  const fd = fs.openSync(tmpPath, 'w', 0o600);
  try {
    fs.writeFileSync(fd, JSON.stringify(marker, null, 2), 'utf-8');
    fs.fsyncSync(fd);
  } finally {
    fs.closeSync(fd);
  }
  fs.renameSync(tmpPath, markerPath);
}

export function readSessionMarker(markerPath: string): ActiveSessionMarker | null {
  if (!markerPath || !fs.existsSync(markerPath)) {
    return null;
  }
  try {
    const parsed = JSON.parse(fs.readFileSync(markerPath, 'utf-8'));
    if (
      parsed &&
      typeof parsed === 'object' &&
      typeof parsed.buildKey === 'string' &&
      typeof parsed.pid === 'number' &&
      typeof parsed.gameId === 'string'
    ) {
      return parsed as ActiveSessionMarker;
    }
  } catch {}
  return null;
}

export function clearSessionMarker(markerPath: string): void {
  try {
    if (fs.existsSync(markerPath)) {
      fs.unlinkSync(markerPath);
    }
  } catch {}
}

export function classifySessionExit(input: SessionExitInput): SessionExitClassification {
  const unsignedCode =
    input.exitCode === null || input.exitCode === undefined ? null : (input.exitCode >>> 0);

  let effectiveFlight: FlightRecorderSnapshot | null = input.flightRecord ?? null;
  if (effectiveFlight && input.expectedPid && effectiveFlight.pid !== input.expectedPid) {
    effectiveFlight = null;
  }
  if (
    effectiveFlight &&
    input.expectedCreateTime100ns &&
    input.expectedCreateTime100ns !== '0' &&
    effectiveFlight.processCreateTime100ns !== '0' &&
    effectiveFlight.processCreateTime100ns !== input.expectedCreateTime100ns
  ) {
    effectiveFlight = null;
  }

  const lastStage = effectiveFlight?.lastStage;

  if (unsignedCode !== null && CRASH_NTSTATUS_CODES.has(unsignedCode)) {
    const hex = formatHex32(unsignedCode);
    return {
      exitClass: 'crash_ntstatus',
      countsAsStrike: true,
      exitCodeHex: hex,
      lastStage,
      reason: `Process terminated with crash NTSTATUS ${hex}`,
    };
  }

  if (input.hasMatchingMinidump) {
    return {
      exitClass: 'crash_minidump',
      countsAsStrike: true,
      exitCodeHex: unsignedCode !== null ? formatHex32(unsignedCode) : undefined,
      lastStage,
      reason: 'Matching minidump file generated during session',
    };
  }

  if (
    effectiveFlight &&
    (effectiveFlight.lastHardwareExceptionCode !== 0 ||
      (effectiveFlight.failureStage !== 'None' && effectiveFlight.failureStage !== 'AntiCheatAbort'))
  ) {
    const codeHex =
      effectiveFlight.lastHardwareExceptionCode !== 0
        ? effectiveFlight.lastHardwareExceptionHex
        : unsignedCode !== null
          ? formatHex32(unsignedCode)
          : undefined;
    return {
      exitClass: 'crash_breadcrumb',
      countsAsStrike: true,
      exitCodeHex: codeHex,
      lastStage,
      reason: `Flight recorder captured ${effectiveFlight.failureStage}`,
    };
  }

  if (unsignedCode === 0 || effectiveFlight?.cleanDetach === true) {
    return {
      exitClass: 'clean_exit',
      countsAsStrike: false,
      exitCodeHex: unsignedCode !== null ? formatHex32(unsignedCode) : '0x00000000',
      lastStage,
      reason: 'Clean process exit',
    };
  }

  if (unsignedCode !== null && MANUAL_KILL_EXIT_CODES.has(unsignedCode)) {
    return {
      exitClass: 'manual_kill',
      countsAsStrike: false,
      exitCodeHex: formatHex32(unsignedCode),
      lastStage,
      reason: `Manual process termination (${formatHex32(unsignedCode)}) without crash evidence`,
    };
  }

  if (
    effectiveFlight &&
    !effectiveFlight.cleanDetach &&
    (effectiveFlight.lastStage === 'BackgroundInit' ||
      effectiveFlight.lastStage === 'HooksInstalling' ||
      effectiveFlight.lastStage === 'InitError')
  ) {
    return {
      exitClass: 'init_crash_breadcrumb',
      countsAsStrike: true,
      exitCodeHex: unsignedCode !== null ? formatHex32(unsignedCode) : undefined,
      lastStage,
      reason: `Session aborted unexpectedly during ${effectiveFlight.lastStage}`,
    };
  }

  return {
    exitClass: 'unknown_exit',
    countsAsStrike: false,
    exitCodeHex: unsignedCode !== null ? formatHex32(unsignedCode) : undefined,
    lastStage,
    reason: 'Non-crash exit without fault evidence',
  };
}

export function findMatchingMinidump(installPath: string, startedAtUtcMs: number): boolean {
  const dirsToCheck: string[] = [];
  if (installPath) dirsToCheck.push(installPath);
  const localAppData = process.env.LOCALAPPDATA || '';
  if (localAppData) {
    dirsToCheck.push(path.join(localAppData, 'CrashDumps'));
  }

  for (const dir of dirsToCheck) {
    if (!dir || !fs.existsSync(dir)) continue;
    try {
      for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
        if (!entry.isFile() || entry.isSymbolicLink()) continue;
        if (!entry.name.toLowerCase().endsWith('.dmp')) continue;
        const stat = fs.statSync(path.join(dir, entry.name));
        if (stat.mtimeMs >= startedAtUtcMs - 2000) {
          return true;
        }
      }
    } catch {}
  }
  return false;
}

export function getDefaultFlightRecorderPath(pid: number): string {
  const localAppData = process.env.LOCALAPPDATA || process.env.TEMP || process.cwd();
  return path.join(localAppData, 'VRInject', 'flight', `flight_${pid}.mmf`);
}

function getElectronAppUserData(): string {
  try {
    const electron = require('electron') as typeof import('electron');
    if (electron?.app) {
      return electron.app.getPath('userData');
    }
  } catch {}
  const base = process.env.APPDATA || process.env.LOCALAPPDATA || process.cwd();
  return path.join(base, 'stereix-launcher');
}

export function getSupervisorDir(): string {
  return path.join(getElectronAppUserData(), 'supervisor');
}

export function getFingerprintCachePath(): string {
  return path.join(getSupervisorDir(), 'build_fingerprints.json');
}

export function getSafeModeStorePath(): string {
  return path.join(getSupervisorDir(), 'safe_mode_store.json');
}

export function getActiveSessionMarkerPath(): string {
  return path.join(getSupervisorDir(), 'active_session.json');
}

export function getSupervisorStore(): SafeModeStore {
  return new SafeModeStore(getSafeModeStorePath());
}

export async function resolveSafeModeStatusForGame(gameId: string): Promise<SafeModeSummary & { buildKey: string }> {
  const store = getSupervisorStore();
  const exePath = gameExeMap[gameId];
  if (exePath && fs.existsSync(exePath)) {
    try {
      const fp = await computeBuildFingerprint(exePath, getFingerprintCachePath());
      const status = store.getStatusForGame(gameId, fp.buildKey);
      return { ...status, buildKey: fp.buildKey };
    } catch {}
  }
  const fallback = store.getStatusForGame(gameId);
  return { ...fallback, buildKey: fallback.buildKey };
}

function isPidAlive(pid: number): boolean {
  if (!Number.isSafeInteger(pid) || pid <= 4) return false;
  try {
    process.kill(pid, 0);
    return true;
  } catch {
    return false;
  }
}

export async function recoverLeftoverSessionOnStartup(): Promise<void> {
  const markerPath = getActiveSessionMarkerPath();
  const marker = readSessionMarker(markerPath);
  if (!marker) return;

  if (isPidAlive(marker.pid)) {
    return;
  }

  const flightRecord = readFlightRecorderFile(marker.flightRecorderPath);
  const hasMinidump = findMatchingMinidump(marker.installPath, marker.startedAtUtcMs);
  const classification = classifySessionExit({
    exitCode: null,
    hasMatchingMinidump: hasMinidump,
    flightRecord,
    expectedPid: marker.pid,
    expectedCreateTime100ns: marker.processCreateTime100ns,
  });

  const store = getSupervisorStore();
  if (classification.countsAsStrike) {
    store.recordStrike(marker.buildKey, marker.gameId, marker.activeFeatures, {
      exitCodeHex: classification.exitCodeHex,
      lastStage: classification.lastStage,
      reason: classification.reason,
    });
  } else if (classification.exitClass === 'clean_exit') {
    store.recordCleanSession(marker.buildKey, marker.gameId);
  }
  clearSessionMarker(markerPath);
}

let supervisorIpcRegistered = false;

export function registerSupervisorIpcHandlers(): void {
  if (supervisorIpcRegistered) return;
  const electron = require('electron') as typeof import('electron');
  if (!electron?.ipcMain) return;
  supervisorIpcRegistered = true;

  electron.ipcMain.handle('supervisor:getSafeModeStatus', async (event: IpcMainInvokeEvent, gameId: string) => {
    assertTrustedIpcSender(event);
    const validId = validateGameId(gameId);
    return await resolveSafeModeStatusForGame(validId);
  });

  electron.ipcMain.handle('supervisor:resetStrikes', async (event: IpcMainInvokeEvent, target: string) => {
    assertTrustedIpcSender(event);
    if (typeof target !== 'string' || target.length === 0 || target.length > 160) {
      throw new Error('Invalid strike reset target');
    }
    const store = getSupervisorStore();
    const reset = store.resetStrikes(target);
    return { success: true, reset };
  });
}
