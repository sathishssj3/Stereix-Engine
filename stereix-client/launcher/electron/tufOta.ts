import * as crypto from 'crypto';
import * as fs from 'fs';
import * as path from 'path';

export const OTA_PINNED_PUBLIC_KEY = `-----BEGIN PUBLIC KEY-----
MCowBQYDK2VwAyEAeSfbx4ROSXaiiYejnxCdmI0A6eRd8/EK0CBAVqGapL0=
-----END PUBLIC KEY-----`;

export const OTA_PINNED_ROOT_PUBLIC_KEY = OTA_PINNED_PUBLIC_KEY;

export interface DelegatedKeyEntry {
  keyId: string;
  role: 'targets' | 'policy';
  algorithm: 'ed25519';
  publicKeyPem: string;
  notBefore: string;
  expiresAt: string;
  revoked?: boolean;
}

export interface KeysBundle {
  schemaVersion: number;
  rootVersion: number;
  issuedAt: string;
  expiresAt: string;
  keys: DelegatedKeyEntry[];
  signature?: string;
}

export interface UpdateManifest {
  schemaVersion?: 1 | 2;
  engineVersion: string;
  keyId?: string;
  timestamp: number;
  issuedAt?: string;
  expiresAt?: string;
  changelog: string;
  features?: string[];
  fixes?: string[];
  files: string[];
  hashes?: Record<string, string>;
  fileSizes?: Record<string, number>;
  signature?: string;
}

export interface PersistedOtaState {
  schemaVersion: number;
  highestTrustedVersion: string;
  lastVerifiedTimestamp: number;
  highestRootVersion: number;
  activeVersion: string;
  previousVersion: string | null;
  updatedAtUtc: string;
}

export interface CurrentVersionPointer {
  schemaVersion: number;
  activeVersion: string;
  previousVersion: string | null;
  swappedAtUtc: string;
}

export type OtaRejectCode =
  | 'INVALID_SCHEMA'
  | 'BAD_ROOT_SIGNATURE'
  | 'KEYS_EXPIRED'
  | 'ROOT_ROLLBACK'
  | 'UNKNOWN_KEY_ID'
  | 'KEY_REVOKED'
  | 'KEY_EXPIRED'
  | 'KEY_NOT_YET_VALID'
  | 'BAD_MANIFEST_SIGNATURE'
  | 'MANIFEST_EXPIRED'
  | 'VERSION_ROLLBACK'
  | 'TIMESTAMP_ROLLBACK'
  | 'MISSING_FILE_METADATA'
  | 'ASSET_SIZE_MISMATCH'
  | 'ASSET_HASH_MISMATCH'
  | 'PAIRED_BINARY_MISMATCH'
  | 'ROLLBACK_UNAVAILABLE'
  | 'ROLLBACK_TAMPERED';

export interface VerifyTrustResult {
  ok: boolean;
  code?: OtaRejectCode;
  error?: string;
  resolvedKeyId?: string;
}

const HEX64_RE = /^[0-9a-fA-F]{64}$/;
const HEX128_RE = /^[0-9a-fA-F]{128}$/;
const TEXT_EXTENSIONS = new Set(['.json', '.hlsl', '.txt', '.md']);

export function parseSemver(v: string): number[] {
  const clean = String(v || '').replace(/^v/i, '').trim();
  const parts = clean.split('.').map((p) => Number.parseInt(p, 10) || 0);
  while (parts.length < 3) parts.push(0);
  return parts;
}

export function compareSemver(v1: string, v2: string): number {
  const p1 = parseSemver(v1);
  const p2 = parseSemver(v2);
  for (let i = 0; i < 3; i++) {
    if (p1[i] > p2[i]) return 1;
    if (p1[i] < p2[i]) return -1;
  }
  return 0;
}

function safeResolveWithinRoot(rootPath: string, relPath: string): string {
  if (!relPath || typeof relPath !== 'string' || path.isAbsolute(relPath)) {
    throw new Error(`Invalid relative OTA asset path: ${relPath}`);
  }
  const root = path.resolve(rootPath);
  const resolved = path.resolve(root, relPath);
  const relative = path.relative(root, resolved);
  if (!relative || relative === '..' || relative.startsWith(`..${path.sep}`) || path.isAbsolute(relative)) {
    throw new Error(`Path traversal rejected in OTA asset path: ${relPath}`);
  }
  return resolved;
}

function writeFileAtomic(targetPath: string, content: Buffer | string): void {
  const dir = path.dirname(targetPath);
  fs.mkdirSync(dir, { recursive: true });
  const tmpPath = `${targetPath}.${process.pid}.tmp`;
  const fd = fs.openSync(tmpPath, 'w', 0o600);
  try {
    if (Buffer.isBuffer(content)) {
      fs.writeSync(fd, content, 0, content.length);
    } else {
      fs.writeFileSync(fd, content, 'utf-8');
    }
    fs.fsyncSync(fd);
  } finally {
    fs.closeSync(fd);
  }
  fs.renameSync(tmpPath, targetPath);
}

export function getCanonicalKeysBundleData(bundle: KeysBundle): Buffer {
  const normalizedKeys = Array.isArray(bundle.keys)
    ? [...bundle.keys]
        .map((k) => ({
          keyId: k.keyId,
          role: k.role,
          algorithm: k.algorithm,
          publicKeyPem: k.publicKeyPem,
          notBefore: k.notBefore,
          expiresAt: k.expiresAt,
          revoked: Boolean(k.revoked),
        }))
        .sort((a, b) => a.keyId.localeCompare(b.keyId))
    : [];

  return Buffer.from(
    JSON.stringify({
      schemaVersion: bundle.schemaVersion,
      rootVersion: bundle.rootVersion,
      issuedAt: bundle.issuedAt,
      expiresAt: bundle.expiresAt,
      keys: normalizedKeys,
    })
  );
}

export function verifyKeysBundle(
  bundle: KeysBundle,
  pinnedRootPublicKeyPem: string = OTA_PINNED_ROOT_PUBLIC_KEY,
  nowMs: number = Date.now(),
  minRootVersion: number = 1
): VerifyTrustResult {
  if (!bundle || typeof bundle !== 'object' || bundle.schemaVersion !== 1 || !Array.isArray(bundle.keys)) {
    return { ok: false, code: 'INVALID_SCHEMA', error: 'Invalid keys.json schema' };
  }
  if (!Number.isInteger(bundle.rootVersion) || bundle.rootVersion < 1) {
    return { ok: false, code: 'INVALID_SCHEMA', error: 'Invalid rootVersion in keys.json' };
  }
  if (!bundle.signature || typeof bundle.signature !== 'string' || !HEX128_RE.test(bundle.signature)) {
    return { ok: false, code: 'BAD_ROOT_SIGNATURE', error: 'Missing or malformed Root signature on keys.json' };
  }

  let sigValid = false;
  try {
    const canonical = getCanonicalKeysBundleData(bundle);
    sigValid = crypto.verify(null, canonical, pinnedRootPublicKeyPem, Buffer.from(bundle.signature, 'hex'));
  } catch {
    sigValid = false;
  }
  if (!sigValid) {
    return { ok: false, code: 'BAD_ROOT_SIGNATURE', error: 'Root signature verification failed for keys.json' };
  }

  if (bundle.rootVersion < minRootVersion) {
    return {
      ok: false,
      code: 'ROOT_ROLLBACK',
      error: `keys.json rootVersion ${bundle.rootVersion} is older than floor ${minRootVersion}`,
    };
  }

  const issuedMs = Date.parse(bundle.issuedAt);
  const expiresMs = Date.parse(bundle.expiresAt);
  if (!Number.isFinite(issuedMs) || !Number.isFinite(expiresMs) || expiresMs <= issuedMs) {
    return { ok: false, code: 'INVALID_SCHEMA', error: 'Invalid issuedAt/expiresAt timestamps in keys.json' };
  }
  if (nowMs >= expiresMs) {
    return { ok: false, code: 'KEYS_EXPIRED', error: `keys.json expired at ${bundle.expiresAt}` };
  }

  return { ok: true };
}

export function resolveDelegatedPublicKey(
  bundle: KeysBundle,
  keyId: string,
  role: 'targets' | 'policy',
  nowMs: number = Date.now()
): { ok: boolean; publicKeyPem?: string; code?: OtaRejectCode; error?: string } {
  const entry = Array.isArray(bundle.keys)
    ? bundle.keys.find((k) => k && k.keyId === keyId && k.role === role)
    : undefined;
  if (!entry) {
    return { ok: false, code: 'UNKNOWN_KEY_ID', error: `Unknown delegated keyId '${keyId}' for role '${role}'` };
  }
  if (entry.algorithm !== 'ed25519' || typeof entry.publicKeyPem !== 'string' || !entry.publicKeyPem.includes('BEGIN PUBLIC KEY')) {
    return { ok: false, code: 'INVALID_SCHEMA', error: `Invalid algorithm or PEM for delegated key '${keyId}'` };
  }
  if (entry.revoked) {
    return { ok: false, code: 'KEY_REVOKED', error: `Delegated key '${keyId}' has been revoked` };
  }

  const notBeforeMs = Date.parse(entry.notBefore);
  const expiresMs = Date.parse(entry.expiresAt);
  if (!Number.isFinite(notBeforeMs) || !Number.isFinite(expiresMs) || expiresMs <= notBeforeMs) {
    return { ok: false, code: 'INVALID_SCHEMA', error: `Invalid validity window on delegated key '${keyId}'` };
  }
  if (nowMs < notBeforeMs) {
    return { ok: false, code: 'KEY_NOT_YET_VALID', error: `Delegated key '${keyId}' not valid until ${entry.notBefore}` };
  }
  if (nowMs >= expiresMs) {
    return { ok: false, code: 'KEY_EXPIRED', error: `Delegated key '${keyId}' expired at ${entry.expiresAt}` };
  }

  return { ok: true, publicKeyPem: entry.publicKeyPem };
}

export function getCanonicalManifestData(manifest: UpdateManifest): Buffer {
  const files = Array.isArray(manifest.files) ? [...manifest.files].sort() : [];
  const hashes: Record<string, string> = {};
  if (manifest.hashes) {
    for (const key of Object.keys(manifest.hashes).sort()) {
      hashes[key] = manifest.hashes[key];
    }
  }

  if (manifest.schemaVersion === 2) {
    const fileSizes: Record<string, number> = {};
    if (manifest.fileSizes) {
      for (const key of Object.keys(manifest.fileSizes).sort()) {
        fileSizes[key] = manifest.fileSizes[key];
      }
    }
    return Buffer.from(
      JSON.stringify({
        schemaVersion: 2,
        engineVersion: manifest.engineVersion,
        keyId: manifest.keyId || '',
        timestamp: manifest.timestamp,
        issuedAt: manifest.issuedAt || '',
        expiresAt: manifest.expiresAt || '',
        files,
        hashes,
        fileSizes,
      })
    );
  }

  return Buffer.from(
    JSON.stringify({
      engineVersion: manifest.engineVersion,
      timestamp: manifest.timestamp,
      files,
      hashes,
    })
  );
}

export function verifyManifestSignature(
  manifest: UpdateManifest,
  pinnedKey: string = OTA_PINNED_PUBLIC_KEY
): boolean {
  if (!manifest || !manifest.signature || typeof manifest.signature !== 'string' || manifest.signature.length < 64) {
    return false;
  }
  try {
    const canonical = getCanonicalManifestData(manifest);
    return crypto.verify(null, canonical, pinnedKey, Buffer.from(manifest.signature, 'hex'));
  } catch {
    return false;
  }
}

export function verifyManifestFreshnessAndTrust(
  manifest: UpdateManifest,
  opts: {
    pinnedRootPublicKeyPem?: string;
    keysBundle?: KeysBundle | null;
    persistedState?: PersistedOtaState | null;
    currentAppVersion: string;
    nowMs?: number;
    requireV2?: boolean;
  }
): VerifyTrustResult {
  const nowMs = opts.nowMs ?? Date.now();
  const rootKey = opts.pinnedRootPublicKeyPem || OTA_PINNED_ROOT_PUBLIC_KEY;

  if (
    !manifest ||
    typeof manifest !== 'object' ||
    typeof manifest.engineVersion !== 'string' ||
    !Number.isFinite(manifest.timestamp) ||
    !Array.isArray(manifest.files) ||
    manifest.files.length === 0 ||
    !manifest.hashes ||
    typeof manifest.hashes !== 'object'
  ) {
    return { ok: false, code: 'INVALID_SCHEMA', error: 'Malformed OTA manifest structure' };
  }

  const isV2 = manifest.schemaVersion === 2 || Boolean(opts.requireV2);
  let resolvedKeyId: string | undefined;

  if (isV2) {
    if (manifest.schemaVersion !== 2) {
      return { ok: false, code: 'INVALID_SCHEMA', error: 'Manifest schemaVersion 2 required' };
    }
    if (!manifest.keyId || typeof manifest.keyId !== 'string') {
      return { ok: false, code: 'UNKNOWN_KEY_ID', error: 'Manifest v2 missing delegated keyId' };
    }
    if (!opts.keysBundle) {
      return { ok: false, code: 'INVALID_SCHEMA', error: 'keys.json delegation bundle missing for manifest v2' };
    }

    const keysRes = verifyKeysBundle(
      opts.keysBundle,
      rootKey,
      nowMs,
      opts.persistedState?.highestRootVersion ?? 1
    );
    if (!keysRes.ok) {
      return keysRes;
    }

    const keyLookup = resolveDelegatedPublicKey(opts.keysBundle, manifest.keyId, 'targets', nowMs);
    if (!keyLookup.ok || !keyLookup.publicKeyPem) {
      return { ok: false, code: keyLookup.code, error: keyLookup.error };
    }
    resolvedKeyId = manifest.keyId;

    if (!verifyManifestSignature(manifest, keyLookup.publicKeyPem)) {
      return { ok: false, code: 'BAD_MANIFEST_SIGNATURE', error: `Manifest v2 signature invalid for keyId '${manifest.keyId}'` };
    }

    const issuedMs = Date.parse(manifest.issuedAt || '');
    const expiresMs = Date.parse(manifest.expiresAt || '');
    if (!Number.isFinite(issuedMs) || !Number.isFinite(expiresMs) || expiresMs <= issuedMs) {
      return { ok: false, code: 'INVALID_SCHEMA', error: 'Manifest v2 missing or invalid issuedAt/expiresAt' };
    }
    if (nowMs >= expiresMs) {
      return { ok: false, code: 'MANIFEST_EXPIRED', error: `Manifest v2 expired at ${manifest.expiresAt}` };
    }

    if (!manifest.fileSizes || typeof manifest.fileSizes !== 'object') {
      return { ok: false, code: 'MISSING_FILE_METADATA', error: 'Manifest v2 missing fileSizes dictionary' };
    }
    for (const file of manifest.files) {
      const h = manifest.hashes[file];
      const sz = manifest.fileSizes[file];
      if (!h || !HEX64_RE.test(h) || !Number.isInteger(sz) || sz < 0) {
        return { ok: false, code: 'MISSING_FILE_METADATA', error: `Missing SHA-256 hash or byte size for '${file}'` };
      }
    }
  } else {
    if (!verifyManifestSignature(manifest, rootKey)) {
      return { ok: false, code: 'BAD_MANIFEST_SIGNATURE', error: 'Manifest signature verification failed' };
    }
    if (manifest.expiresAt !== undefined) {
      const expiresMs = Date.parse(manifest.expiresAt);
      if (!Number.isFinite(expiresMs)) {
        return { ok: false, code: 'INVALID_SCHEMA', error: 'Invalid expiresAt timestamp in manifest' };
      }
      if (nowMs >= expiresMs) {
        return { ok: false, code: 'MANIFEST_EXPIRED', error: `Manifest expired at ${manifest.expiresAt}` };
      }
    }
    for (const file of manifest.files) {
      const h = manifest.hashes[file];
      if (!h || !HEX64_RE.test(h)) {
        return { ok: false, code: 'MISSING_FILE_METADATA', error: `Missing valid 64-char SHA-256 for '${file}'` };
      }
    }
  }

  let versionFloor = opts.currentAppVersion || '0.0.0';
  if (
    opts.persistedState?.highestTrustedVersion &&
    compareSemver(opts.persistedState.highestTrustedVersion, versionFloor) > 0
  ) {
    versionFloor = opts.persistedState.highestTrustedVersion;
  }

  const verCmp = compareSemver(manifest.engineVersion, versionFloor);
  if (verCmp < 0) {
    return {
      ok: false,
      code: 'VERSION_ROLLBACK',
      error: `Version downgrade rejected: manifest ${manifest.engineVersion} < floor ${versionFloor}`,
    };
  }
  if (
    verCmp === 0 &&
    opts.persistedState &&
    Number.isFinite(opts.persistedState.lastVerifiedTimestamp) &&
    opts.persistedState.lastVerifiedTimestamp > 0 &&
    manifest.timestamp < opts.persistedState.lastVerifiedTimestamp
  ) {
    return {
      ok: false,
      code: 'TIMESTAMP_ROLLBACK',
      error: `Timestamp rollback rejected: manifest ${manifest.timestamp} < floor ${opts.persistedState.lastVerifiedTimestamp}`,
    };
  }

  return { ok: true, resolvedKeyId };
}

export class OtaTrustStateStore {
  private readonly filePath: string;

  constructor(storeFilePath: string) {
    this.filePath = storeFilePath;
  }

  load(defaultAppVersion: string): PersistedOtaState {
    const initial: PersistedOtaState = {
      schemaVersion: 1,
      highestTrustedVersion: defaultAppVersion || '0.0.0',
      lastVerifiedTimestamp: 0,
      highestRootVersion: 1,
      activeVersion: defaultAppVersion || '0.0.0',
      previousVersion: null,
      updatedAtUtc: new Date(0).toISOString(),
    };
    if (!this.filePath || !fs.existsSync(this.filePath)) {
      return initial;
    }
    try {
      const parsed = JSON.parse(fs.readFileSync(this.filePath, 'utf-8'));
      if (!parsed || typeof parsed !== 'object' || typeof parsed.highestTrustedVersion !== 'string') {
        throw new Error('Malformed persisted OTA trust state');
      }
      const highestTrustedVersion =
        compareSemver(parsed.highestTrustedVersion, initial.highestTrustedVersion) >= 0
          ? parsed.highestTrustedVersion
          : initial.highestTrustedVersion;
      return {
        schemaVersion: 1,
        highestTrustedVersion,
        lastVerifiedTimestamp: Number.isFinite(parsed.lastVerifiedTimestamp) ? parsed.lastVerifiedTimestamp : 0,
        highestRootVersion:
          Number.isInteger(parsed.highestRootVersion) && parsed.highestRootVersion >= 1
            ? parsed.highestRootVersion
            : 1,
        activeVersion: typeof parsed.activeVersion === 'string' ? parsed.activeVersion : initial.activeVersion,
        previousVersion: typeof parsed.previousVersion === 'string' ? parsed.previousVersion : null,
        updatedAtUtc: typeof parsed.updatedAtUtc === 'string' ? parsed.updatedAtUtc : initial.updatedAtUtc,
      };
    } catch (err: any) {
      console.warn(`[TufOta] Resetting corrupt OTA trust state (${this.filePath}): ${err?.message || err}`);
      return initial;
    }
  }

  save(state: PersistedOtaState): void {
    writeFileAtomic(this.filePath, JSON.stringify(state, null, 2));
  }

  recordTrustedPromotion(
    manifest: UpdateManifest,
    opts: { rootVersion?: number; previousVersion?: string | null; defaultAppVersion: string }
  ): PersistedOtaState {
    const prev = this.load(opts.defaultAppVersion);
    let highestVer = prev.highestTrustedVersion;
    if (compareSemver(manifest.engineVersion, highestVer) > 0) {
      highestVer = manifest.engineVersion;
    }
    const nextRoot = Math.max(prev.highestRootVersion, opts.rootVersion ?? 1);
    const nextState: PersistedOtaState = {
      schemaVersion: 1,
      highestTrustedVersion: highestVer,
      lastVerifiedTimestamp: Math.max(prev.lastVerifiedTimestamp, manifest.timestamp),
      highestRootVersion: nextRoot,
      activeVersion: manifest.engineVersion,
      previousVersion: opts.previousVersion ?? prev.previousVersion,
      updatedAtUtc: new Date().toISOString(),
    };
    this.save(nextState);
    return nextState;
  }

  recordRollbackPointer(restoredVersion: string, defaultAppVersion: string): PersistedOtaState {
    const prev = this.load(defaultAppVersion);
    const nextState: PersistedOtaState = {
      schemaVersion: 1,
      highestTrustedVersion: prev.highestTrustedVersion,
      lastVerifiedTimestamp: prev.lastVerifiedTimestamp,
      highestRootVersion: prev.highestRootVersion,
      activeVersion: restoredVersion,
      previousVersion: null,
      updatedAtUtc: new Date().toISOString(),
    };
    this.save(nextState);
    return nextState;
  }
}

export function verifyAssetBuffer(
  fileName: string,
  buffer: Buffer,
  expectedHash: string,
  expectedSize?: number
): { ok: boolean; verifiedBuffer?: Buffer; code?: OtaRejectCode; error?: string } {
  if (!expectedHash || typeof expectedHash !== 'string' || !HEX64_RE.test(expectedHash.trim())) {
    return {
      ok: false,
      code: 'MISSING_FILE_METADATA',
      error: `Missing or invalid 64-char SHA-256 hash for OTA asset ${fileName}`,
    };
  }
  const targetHash = expectedHash.trim().toLowerCase();
  const ext = path.extname(fileName).toLowerCase();
  const isTextAsset = TEXT_EXTENSIONS.has(ext);

  if (!isTextAsset && expectedSize !== undefined && buffer.length !== expectedSize) {
    return {
      ok: false,
      code: 'ASSET_SIZE_MISMATCH',
      error: `Size mismatch for binary ${fileName}: expected ${expectedSize} bytes, got ${buffer.length}`,
    };
  }

  const rawHash = crypto.createHash('sha256').update(buffer).digest('hex').toLowerCase();
  if (rawHash === targetHash) {
    if (expectedSize !== undefined && buffer.length !== expectedSize) {
      return {
        ok: false,
        code: 'ASSET_SIZE_MISMATCH',
        error: `Size mismatch for ${fileName}: expected ${expectedSize} bytes, got ${buffer.length}`,
      };
    }
    return { ok: true, verifiedBuffer: buffer };
  }

  if (isTextAsset) {
    const asText = buffer.toString('utf-8');
    const lfBuf = Buffer.from(asText.replace(/\r\n/g, '\n'), 'utf-8');
    if (
      crypto.createHash('sha256').update(lfBuf).digest('hex').toLowerCase() === targetHash &&
      (expectedSize === undefined || lfBuf.length === expectedSize)
    ) {
      return { ok: true, verifiedBuffer: lfBuf };
    }
    const crlfBuf = Buffer.from(asText.replace(/\r\n/g, '\n').replace(/\n/g, '\r\n'), 'utf-8');
    if (
      crypto.createHash('sha256').update(crlfBuf).digest('hex').toLowerCase() === targetHash &&
      (expectedSize === undefined || crlfBuf.length === expectedSize)
    ) {
      return { ok: true, verifiedBuffer: crlfBuf };
    }
  }

  if (expectedSize !== undefined && buffer.length !== expectedSize) {
    return {
      ok: false,
      code: 'ASSET_SIZE_MISMATCH',
      error: `Size mismatch for ${fileName}: expected ${expectedSize} bytes, got ${buffer.length}`,
    };
  }

  return {
    ok: false,
    code: 'ASSET_HASH_MISMATCH',
    error: `Integrity check failed for ${fileName}: expected SHA-256 ${targetHash}, got ${rawHash}`,
  };
}

export function verifyPairedEngineBinaries(
  dir: string,
  files: string[]
): { ok: boolean; code?: OtaRejectCode; error?: string } {
  const dllEntry = files.find((f) => path.basename(f).toLowerCase() === 'vrinject.dll');
  const cliEntry = files.find((f) => path.basename(f).toLowerCase() === 'vr-inject-cli.exe');

  if (Boolean(dllEntry) !== Boolean(cliEntry)) {
    return {
      ok: false,
      code: 'PAIRED_BINARY_MISMATCH',
      error: 'OTA bundle must ship paired vrinject.dll and vr-inject-cli.exe together',
    };
  }
  if (!dllEntry || !cliEntry) {
    return { ok: true };
  }

  const dllPath = safeResolveWithinRoot(dir, dllEntry);
  const cliPath = safeResolveWithinRoot(dir, cliEntry);
  if (!fs.existsSync(dllPath) || !fs.existsSync(cliPath)) {
    return {
      ok: false,
      code: 'PAIRED_BINARY_MISMATCH',
      error: 'Paired engine binary missing in staged OTA directory',
    };
  }

  const dllHashUpper = crypto
    .createHash('sha256')
    .update(fs.readFileSync(dllPath))
    .digest('hex')
    .toUpperCase();
  const cliBuf = fs.readFileSync(cliPath);
  const hashUtf16Le = Buffer.from(dllHashUpper, 'utf16le');
  if (!cliBuf.includes(hashUtf16Le)) {
    return {
      ok: false,
      code: 'PAIRED_BINARY_MISMATCH',
      error: `Mismatched pair: vr-inject-cli.exe does not embed expected SHA-256 of vrinject.dll (${dllHashUpper.slice(0, 12)}...)`,
    };
  }
  return { ok: true };
}

export function readCurrentVersionPointer(updatesDir: string): CurrentVersionPointer | null {
  const curPath = path.join(updatesDir, 'current.json');
  if (!fs.existsSync(curPath)) return null;
  try {
    const parsed = JSON.parse(fs.readFileSync(curPath, 'utf-8'));
    if (parsed && typeof parsed === 'object' && typeof parsed.activeVersion === 'string') {
      return {
        schemaVersion: 1,
        activeVersion: parsed.activeVersion,
        previousVersion: typeof parsed.previousVersion === 'string' ? parsed.previousVersion : null,
        swappedAtUtc: typeof parsed.swappedAtUtc === 'string' ? parsed.swappedAtUtc : '',
      };
    }
  } catch {}
  return null;
}

export async function installVerifiedOtaBundle(params: {
  updatesDir: string;
  trustStatePath: string;
  manifest: UpdateManifest;
  keysBundle?: KeysBundle | null;
  pinnedRootPublicKeyPem?: string;
  currentAppVersion: string;
  requireV2?: boolean;
  nowMs?: number;
  fetchFileBytes: (relPath: string) => Promise<Buffer>;
}): Promise<{
  ok: boolean;
  code?: OtaRejectCode;
  error?: string;
  installedVersion?: string;
  previousVersion?: string | null;
}> {
  const trustStore = new OtaTrustStateStore(params.trustStatePath);
  const persistedState = trustStore.load(params.currentAppVersion);

  const trustRes = verifyManifestFreshnessAndTrust(params.manifest, {
    pinnedRootPublicKeyPem: params.pinnedRootPublicKeyPem,
    keysBundle: params.keysBundle,
    persistedState,
    currentAppVersion: params.currentAppVersion,
    nowMs: params.nowMs,
    requireV2: params.requireV2,
  });
  if (!trustRes.ok) {
    return { ok: false, code: trustRes.code, error: trustRes.error };
  }

  fs.mkdirSync(params.updatesDir, { recursive: true });
  const stagingDir = path.join(
    params.updatesDir,
    `.staging_${params.manifest.engineVersion}_${Date.now()}_${process.pid}`
  );
  fs.mkdirSync(stagingDir, { recursive: true });

  try {
    const stagedFiles: Array<{ relFile: string; stagedPath: string; finalDest: string; versionDest: string }> = [];
    const versionDir = safeResolveWithinRoot(params.updatesDir, path.join('versions', params.manifest.engineVersion));

    for (const relFile of params.manifest.files) {
      const stagedPath = safeResolveWithinRoot(stagingDir, relFile);
      const finalDest = safeResolveWithinRoot(params.updatesDir, relFile);
      const versionDest = safeResolveWithinRoot(versionDir, relFile);
      const expectedHash = params.manifest.hashes?.[relFile] || '';
      const expectedSize = params.manifest.fileSizes?.[relFile];

      const rawBytes = await params.fetchFileBytes(relFile);
      const assetCheck = verifyAssetBuffer(relFile, rawBytes, expectedHash, expectedSize);
      if (!assetCheck.ok || !assetCheck.verifiedBuffer) {
        return { ok: false, code: assetCheck.code, error: assetCheck.error };
      }

      fs.mkdirSync(path.dirname(stagedPath), { recursive: true });
      fs.writeFileSync(stagedPath, assetCheck.verifiedBuffer);
      stagedFiles.push({ relFile, stagedPath, finalDest, versionDest });
    }

    const pairRes = verifyPairedEngineBinaries(stagingDir, params.manifest.files);
    if (!pairRes.ok) {
      return { ok: false, code: pairRes.code, error: pairRes.error };
    }

    // Populate immutable versioned snapshot versions/<engineVersion>/
    if (fs.existsSync(versionDir)) {
      fs.rmSync(versionDir, { recursive: true, force: true });
    }
    fs.mkdirSync(versionDir, { recursive: true });
    for (const item of stagedFiles) {
      fs.mkdirSync(path.dirname(item.versionDest), { recursive: true });
      fs.copyFileSync(item.stagedPath, item.versionDest);
    }
    writeFileAtomic(path.join(versionDir, 'manifest.json'), JSON.stringify(params.manifest, null, 2));
    if (params.keysBundle) {
      writeFileAtomic(path.join(versionDir, 'keys.json'), JSON.stringify(params.keysBundle, null, 2));
    }

    // Determine N-1 previousVersion only if versions/<prev> snapshot actually exists on disk
    const existingPtr = readCurrentVersionPointer(params.updatesDir);
    let installedVer: string | null = existingPtr?.activeVersion ?? null;
    if (!installedVer) {
      const installedManifestPath = path.join(params.updatesDir, 'installed_manifest.json');
      if (fs.existsSync(installedManifestPath)) {
        try {
          const curManifest = JSON.parse(fs.readFileSync(installedManifestPath, 'utf-8'));
          if (typeof curManifest?.engineVersion === 'string') {
            installedVer = curManifest.engineVersion;
          }
        } catch {}
      }
    }
    const previousVersion =
      installedVer &&
      installedVer !== params.manifest.engineVersion &&
      fs.existsSync(path.join(params.updatesDir, 'versions', installedVer, 'manifest.json'))
        ? installedVer
        : null;

    // Atomically promote verified files into active updatesDir
    for (const item of stagedFiles) {
      fs.mkdirSync(path.dirname(item.finalDest), { recursive: true });
      const promoteTmp = `${item.finalDest}.promote_${process.pid}.tmp`;
      fs.copyFileSync(item.versionDest, promoteTmp);
      fs.renameSync(promoteTmp, item.finalDest);
    }

    if (params.keysBundle) {
      writeFileAtomic(path.join(params.updatesDir, 'keys.json'), JSON.stringify(params.keysBundle, null, 2));
    }
    writeFileAtomic(path.join(params.updatesDir, 'installed_manifest.json'), JSON.stringify(params.manifest, null, 2));
    const pointer: CurrentVersionPointer = {
      schemaVersion: 1,
      activeVersion: params.manifest.engineVersion,
      previousVersion,
      swappedAtUtc: new Date().toISOString(),
    };
    writeFileAtomic(path.join(params.updatesDir, 'current.json'), JSON.stringify(pointer, null, 2));

    trustStore.recordTrustedPromotion(params.manifest, {
      rootVersion: params.keysBundle?.rootVersion ?? 1,
      previousVersion,
      defaultAppVersion: params.currentAppVersion,
    });

    // Retain only active and N-1 version snapshots under versions/
    const versionsRoot = path.join(params.updatesDir, 'versions');
    if (fs.existsSync(versionsRoot)) {
      for (const entry of fs.readdirSync(versionsRoot, { withFileTypes: true })) {
        if (!entry.isDirectory()) continue;
        if (entry.name !== params.manifest.engineVersion && entry.name !== previousVersion) {
          try {
            fs.rmSync(path.join(versionsRoot, entry.name), { recursive: true, force: true });
          } catch {}
        }
      }
    }

    return {
      ok: true,
      installedVersion: params.manifest.engineVersion,
      previousVersion,
    };
  } finally {
    try {
      fs.rmSync(stagingDir, { recursive: true, force: true });
    } catch {}
  }
}

export function rollbackToPreviousVersion(params: {
  updatesDir: string;
  trustStatePath: string;
  pinnedRootPublicKeyPem?: string;
  currentAppVersion: string;
  nowMs?: number;
}): {
  ok: boolean;
  code?: OtaRejectCode;
  error?: string;
  restoredVersion?: string;
} {
  const ptr = readCurrentVersionPointer(params.updatesDir);
  if (!ptr || !ptr.previousVersion) {
    return {
      ok: false,
      code: 'ROLLBACK_UNAVAILABLE',
      error: 'No previous OTA version snapshot (N-1) available for rollback',
    };
  }

  let versionDir: string;
  try {
    versionDir = safeResolveWithinRoot(params.updatesDir, path.join('versions', ptr.previousVersion));
  } catch (err: any) {
    return { ok: false, code: 'ROLLBACK_TAMPERED', error: err?.message || 'Invalid rollback version path' };
  }

  const backupManifestPath = path.join(versionDir, 'manifest.json');
  if (!fs.existsSync(backupManifestPath)) {
    return {
      ok: false,
      code: 'ROLLBACK_UNAVAILABLE',
      error: `Backup snapshot missing manifest for version ${ptr.previousVersion}`,
    };
  }

  let backupManifest: UpdateManifest;
  let backupKeys: KeysBundle | null = null;
  try {
    backupManifest = JSON.parse(fs.readFileSync(backupManifestPath, 'utf-8'));
    const backupKeysPath = path.join(versionDir, 'keys.json');
    if (fs.existsSync(backupKeysPath)) {
      backupKeys = JSON.parse(fs.readFileSync(backupKeysPath, 'utf-8'));
    }
  } catch {
    return { ok: false, code: 'ROLLBACK_TAMPERED', error: 'Corrupt N-1 backup manifest JSON' };
  }

  if (
    !backupManifest ||
    backupManifest.engineVersion !== ptr.previousVersion ||
    !Array.isArray(backupManifest.files) ||
    !backupManifest.hashes
  ) {
    return { ok: false, code: 'ROLLBACK_TAMPERED', error: 'N-1 backup manifest metadata mismatch' };
  }

  // Re-verify signature against Root/delegated key cleanly (ignoring rollback floor since rollback is user-initiated N-1 restore)
  const rootKey = params.pinnedRootPublicKeyPem || OTA_PINNED_ROOT_PUBLIC_KEY;
  if (backupManifest.schemaVersion === 2) {
    if (!backupKeys || !backupManifest.keyId) {
      return { ok: false, code: 'ROLLBACK_TAMPERED', error: 'N-1 v2 snapshot missing delegation keys' };
    }
    const issuedMs = backupManifest.issuedAt ? Date.parse(backupManifest.issuedAt) : NaN;
    const evalTimeMs =
      params.nowMs ?? (Number.isFinite(issuedMs) ? issuedMs + 1 : Date.now());
    const rootOk = verifyKeysBundle(backupKeys, rootKey, evalTimeMs, 1);
    if (!rootOk.ok) {
      return { ok: false, code: 'ROLLBACK_TAMPERED', error: rootOk.error };
    }
    const keyRes = resolveDelegatedPublicKey(backupKeys, backupManifest.keyId, 'targets', evalTimeMs);
    if (!keyRes.ok || !keyRes.publicKeyPem || !verifyManifestSignature(backupManifest, keyRes.publicKeyPem)) {
      return { ok: false, code: 'ROLLBACK_TAMPERED', error: 'N-1 backup manifest signature failed verification' };
    }
  } else if (!verifyManifestSignature(backupManifest, rootKey)) {
    return { ok: false, code: 'ROLLBACK_TAMPERED', error: 'N-1 backup manifest signature failed verification' };
  }

  // Re-verify every file in N-1 snapshot before touching live updatesDir
  const restoreList: Array<{ src: string; dst: string }> = [];
  for (const relFile of backupManifest.files) {
    let src: string;
    let dst: string;
    try {
      src = safeResolveWithinRoot(versionDir, relFile);
      dst = safeResolveWithinRoot(params.updatesDir, relFile);
    } catch (err: any) {
      return { ok: false, code: 'ROLLBACK_TAMPERED', error: err?.message || 'Invalid backup file path' };
    }
    if (!fs.existsSync(src)) {
      return { ok: false, code: 'ROLLBACK_TAMPERED', error: `N-1 snapshot missing asset ${relFile}` };
    }
    const buf = fs.readFileSync(src);
    const assetRes = verifyAssetBuffer(
      relFile,
      buf,
      backupManifest.hashes[relFile] || '',
      backupManifest.fileSizes?.[relFile]
    );
    if (!assetRes.ok) {
      return { ok: false, code: 'ROLLBACK_TAMPERED', error: assetRes.error };
    }
    restoreList.push({ src, dst });
  }

  const pairRes = verifyPairedEngineBinaries(versionDir, backupManifest.files);
  if (!pairRes.ok) {
    return { ok: false, code: 'ROLLBACK_TAMPERED', error: pairRes.error };
  }

  // Restore files atomically
  for (const item of restoreList) {
    fs.mkdirSync(path.dirname(item.dst), { recursive: true });
    const tmp = `${item.dst}.rollback_${process.pid}.tmp`;
    fs.copyFileSync(item.src, tmp);
    fs.renameSync(tmp, item.dst);
  }

  if (backupKeys) {
    writeFileAtomic(path.join(params.updatesDir, 'keys.json'), JSON.stringify(backupKeys, null, 2));
  }
  writeFileAtomic(
    path.join(params.updatesDir, 'installed_manifest.json'),
    JSON.stringify(backupManifest, null, 2)
  );
  const nextPtr: CurrentVersionPointer = {
    schemaVersion: 1,
    activeVersion: backupManifest.engineVersion,
    previousVersion: null,
    swappedAtUtc: new Date().toISOString(),
  };
  writeFileAtomic(path.join(params.updatesDir, 'current.json'), JSON.stringify(nextPtr, null, 2));

  const trustStore = new OtaTrustStateStore(params.trustStatePath);
  trustStore.recordRollbackPointer(backupManifest.engineVersion, params.currentAppVersion);

  return { ok: true, restoredVersion: backupManifest.engineVersion };
}
