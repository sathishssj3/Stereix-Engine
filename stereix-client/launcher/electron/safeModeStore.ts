import * as fs from 'fs';
import * as path from 'path';

export const SAFE_MODE_STRIKE_THRESHOLD = 2;
export const CLEAN_SESSIONS_TO_RESET = 3;

export interface BuildSafeModeRecord {
  buildKey: string;
  gameId: string;
  strikesByFeature: Record<string, number>;
  maxStrikeCount: number;
  safeModeActive: boolean;
  safeModeReason: string;
  consecutiveCleanSessions: number;
  lastExitCodeHex?: string;
  lastStage?: string;
  updatedAtUtc: string;
}

export interface SafeModeStoreFile {
  schemaVersion: number;
  records: Record<string, BuildSafeModeRecord>;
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

function emptyStore(): SafeModeStoreFile {
  return { schemaVersion: 1, records: Object.create(null) };
}

function writeJsonAtomic(filePath: string, payload: unknown): void {
  const dir = path.dirname(filePath);
  fs.mkdirSync(dir, { recursive: true });
  const tmpPath = `${filePath}.${process.pid}.tmp`;
  const fd = fs.openSync(tmpPath, 'w', 0o600);
  try {
    fs.writeFileSync(fd, JSON.stringify(payload, null, 2), 'utf-8');
    fs.fsyncSync(fd);
  } finally {
    fs.closeSync(fd);
  }
  fs.renameSync(tmpPath, filePath);
}

function sanitizeRecord(key: string, raw: any): BuildSafeModeRecord | null {
  if (!raw || typeof raw !== 'object') return null;
  if (typeof raw.buildKey !== 'string' || typeof raw.gameId !== 'string') return null;

  const strikesByFeature: Record<string, number> = Object.create(null);
  let maxStrikeCount = 0;
  if (raw.strikesByFeature && typeof raw.strikesByFeature === 'object') {
    for (const [feat, count] of Object.entries(raw.strikesByFeature as Record<string, unknown>)) {
      const n = Number(count);
      if (Number.isInteger(n) && n >= 0) {
        strikesByFeature[feat] = n;
        if (n > maxStrikeCount) maxStrikeCount = n;
      }
    }
  }

  return {
    buildKey: raw.buildKey || key,
    gameId: raw.gameId,
    strikesByFeature,
    maxStrikeCount,
    safeModeActive: Boolean(raw.safeModeActive) || maxStrikeCount >= SAFE_MODE_STRIKE_THRESHOLD,
    safeModeReason: typeof raw.safeModeReason === 'string' ? raw.safeModeReason : '',
    consecutiveCleanSessions:
      Number.isInteger(raw.consecutiveCleanSessions) && raw.consecutiveCleanSessions >= 0
        ? raw.consecutiveCleanSessions
        : 0,
    lastExitCodeHex: typeof raw.lastExitCodeHex === 'string' ? raw.lastExitCodeHex : undefined,
    lastStage: typeof raw.lastStage === 'string' ? raw.lastStage : undefined,
    updatedAtUtc: typeof raw.updatedAtUtc === 'string' ? raw.updatedAtUtc : new Date(0).toISOString(),
  };
}

export class SafeModeStore {
  private readonly storePath: string;
  private recoveredFlag = false;

  constructor(storeFilePath: string) {
    this.storePath = storeFilePath;
  }

  load(): SafeModeStoreFile {
    if (!fs.existsSync(this.storePath)) {
      return emptyStore();
    }
    try {
      const raw = fs.readFileSync(this.storePath, 'utf-8');
      const parsed = JSON.parse(raw);
      if (!parsed || typeof parsed !== 'object' || !parsed.records || typeof parsed.records !== 'object' || Array.isArray(parsed.records)) {
        throw new Error('Malformed safe_mode_store structure');
      }
      const cleanRecords: Record<string, BuildSafeModeRecord> = Object.create(null);
      for (const [k, v] of Object.entries(parsed.records as Record<string, unknown>)) {
        const sanitized = sanitizeRecord(k, v);
        if (sanitized) {
          cleanRecords[k] = sanitized;
        }
      }
      return { schemaVersion: 1, records: cleanRecords };
    } catch (err: any) {
      console.warn(`[SafeModeStore] Corrupt store at ${this.storePath}; rebuilding cleanly: ${err?.message || err}`);
      const rebuilt = emptyStore();
      this.recoveredFlag = true;
      try {
        writeJsonAtomic(this.storePath, rebuilt);
      } catch {}
      return rebuilt;
    }
  }

  private save(store: SafeModeStoreFile): void {
    writeJsonAtomic(this.storePath, store);
  }

  private toSummary(rec: BuildSafeModeRecord | undefined, buildKey: string, gameId: string): SafeModeSummary {
    const base: SafeModeSummary = rec
      ? {
          buildKey: rec.buildKey,
          gameId: rec.gameId,
          safeModeActive: rec.safeModeActive,
          safeModeReason: rec.safeModeReason,
          maxStrikeCount: rec.maxStrikeCount,
          strikesByFeature: { ...rec.strikesByFeature },
          consecutiveCleanSessions: rec.consecutiveCleanSessions,
        }
      : {
          buildKey,
          gameId,
          safeModeActive: false,
          safeModeReason: '',
          maxStrikeCount: 0,
          strikesByFeature: {},
          consecutiveCleanSessions: 0,
        };
    if (this.recoveredFlag) {
      base.recoveredFromCorruption = true;
    }
    return base;
  }

  syncBuildKeyForGame(gameId: string, currentBuildKey: string): boolean {
    if (!gameId || !currentBuildKey) return false;
    const store = this.load();
    let removed = false;
    for (const [k, rec] of Object.entries(store.records)) {
      if (rec.gameId === gameId && rec.buildKey !== currentBuildKey) {
        delete store.records[k];
        removed = true;
      }
    }
    if (removed) {
      this.save(store);
    }
    return removed;
  }

  getStatus(buildKey: string, gameId = ''): SafeModeSummary {
    const store = this.load();
    return this.toSummary(store.records[buildKey], buildKey, gameId);
  }

  getStatusForGame(gameId: string, currentBuildKey?: string): SafeModeSummary {
    if (currentBuildKey) {
      this.syncBuildKeyForGame(gameId, currentBuildKey);
      return this.getStatus(currentBuildKey, gameId);
    }
    const store = this.load();
    const rec = Object.values(store.records).find((r) => r.gameId === gameId);
    return this.toSummary(rec, rec?.buildKey || '', gameId);
  }

  recordStrike(
    buildKey: string,
    gameId: string,
    activeFeatures: string[],
    meta?: { exitCodeHex?: string; lastStage?: string; reason?: string }
  ): SafeModeSummary {
    if (!buildKey) {
      return this.toSummary(undefined, '', gameId);
    }
    const store = this.load();
    if (gameId) {
      for (const [k, existing] of Object.entries(store.records)) {
        if (existing.gameId === gameId && existing.buildKey !== buildKey) {
          delete store.records[k];
        }
      }
    }

    const rec: BuildSafeModeRecord = store.records[buildKey] || {
      buildKey,
      gameId,
      strikesByFeature: Object.create(null),
      maxStrikeCount: 0,
      safeModeActive: false,
      safeModeReason: '',
      consecutiveCleanSessions: 0,
      updatedAtUtc: new Date().toISOString(),
    };

    const features = Array.from(new Set(activeFeatures.filter((f) => typeof f === 'string' && f.trim().length > 0)));
    if (features.length === 0) {
      features.push('core_session');
    }

    for (const feat of features) {
      rec.strikesByFeature[feat] = (rec.strikesByFeature[feat] ?? 0) + 1;
    }

    let maxStrike = 0;
    const trippedFeatures: string[] = [];
    for (const [feat, count] of Object.entries(rec.strikesByFeature)) {
      if (count > maxStrike) maxStrike = count;
      if (count >= SAFE_MODE_STRIKE_THRESHOLD) {
        trippedFeatures.push(feat);
      }
    }

    rec.gameId = gameId || rec.gameId;
    rec.maxStrikeCount = maxStrike;
    rec.consecutiveCleanSessions = 0;
    rec.lastExitCodeHex = meta?.exitCodeHex ?? rec.lastExitCodeHex;
    rec.lastStage = meta?.lastStage ?? rec.lastStage;
    rec.updatedAtUtc = new Date().toISOString();

    if (maxStrike >= SAFE_MODE_STRIKE_THRESHOLD) {
      rec.safeModeActive = true;
      const contextParts = [meta?.reason, meta?.exitCodeHex ? `code ${meta.exitCodeHex}` : '', meta?.lastStage ? `stage ${meta.lastStage}` : ''].filter(Boolean);
      const contextText = contextParts.length > 0 ? ` (${contextParts.join(', ')})` : '';
      rec.safeModeReason = `Safe Mode triggered after ${maxStrike} crash strikes on [${trippedFeatures.join(', ')}]${contextText}. Stereo locked to T3/T4 OSR; Layer 2/AI/Hands disabled.`;
    }

    store.records[buildKey] = rec;
    this.save(store);
    return this.toSummary(rec, buildKey, rec.gameId);
  }

  recordCleanSession(buildKey: string, gameId: string): SafeModeSummary {
    if (!buildKey) {
      return this.toSummary(undefined, '', gameId);
    }
    const store = this.load();
    const rec = store.records[buildKey];
    if (!rec) {
      return this.toSummary(undefined, buildKey, gameId);
    }

    rec.consecutiveCleanSessions += 1;
    rec.updatedAtUtc = new Date().toISOString();
    if (rec.consecutiveCleanSessions >= CLEAN_SESSIONS_TO_RESET) {
      rec.strikesByFeature = Object.create(null);
      rec.maxStrikeCount = 0;
      rec.safeModeActive = false;
      rec.safeModeReason = '';
      rec.consecutiveCleanSessions = 0;
      rec.lastExitCodeHex = undefined;
      rec.lastStage = undefined;
    }

    store.records[buildKey] = rec;
    this.save(store);
    return this.toSummary(rec, buildKey, rec.gameId);
  }

  resetStrikes(targetKeyOrGameId: string): boolean {
    if (!targetKeyOrGameId) return false;
    const store = this.load();
    let changed = false;
    for (const [k, rec] of Object.entries(store.records)) {
      if (k === targetKeyOrGameId || rec.buildKey === targetKeyOrGameId || rec.gameId === targetKeyOrGameId) {
        delete store.records[k];
        changed = true;
      }
    }
    if (changed) {
      this.save(store);
    }
    return changed;
  }
}

export function extractActiveFeatureNames(config: Record<string, any> | null | undefined): string[] {
  const features: string[] = ['core_session'];
  if (!config || typeof config !== 'object') {
    return features;
  }
  if (config.enableLayer2Adapter === true) features.push('layer2_adapter');
  if (config.enableNeuralInpainter === true || config.aiInpainting === true) features.push('neural_inpainter');
  if (config.enableHandInteraction === true) features.push('hand_interaction');
  if (config.depthSubmission === true) features.push('depth_submission');
  if (config.enableDredDiagnostics === true) features.push('dred_diagnostics');
  if (config.enableStageTelemetry === true) features.push('stage_telemetry');
  return features;
}

export function applySafeModeOverrides<T extends Record<string, any>>(config: T): T {
  return {
    ...config,
    stereoModePreference: 'OSR',
    enableNeuralInpainter: false,
    aiInpainting: false,
    enableLayer2Adapter: false,
    enableHandInteraction: false,
    depthSubmission: false,
    allowSyntheticFppViewmodel: false,
  };
}
