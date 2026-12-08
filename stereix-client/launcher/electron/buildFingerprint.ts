import * as crypto from 'crypto';
import * as fs from 'fs';
import * as path from 'path';

export interface BuildFingerprint {
  exePath: string;
  sha256: string;
  fileSize: number;
  mtimeMs: number;
  buildKey: string;
  fromCache: boolean;
}

interface CacheEntry {
  sha256: string;
  fileSize: number;
  mtimeMs: number;
  buildKey: string;
  updatedAtUtc: string;
}

interface FingerprintCacheFile {
  schemaVersion: number;
  entries: Record<string, CacheEntry>;
}

const BUILD_KEY_RE = /^[0-9a-f]{64}:[0-9]{1,20}$/;

export function isValidBuildKey(value: string): boolean {
  return typeof value === 'string' && BUILD_KEY_RE.test(value);
}

export function normalizeFingerprintPath(filePath: string): string {
  let resolved = path.resolve(filePath);
  try {
    resolved = fs.realpathSync.native(resolved);
  } catch {}
  return process.platform === 'win32' ? resolved.toLowerCase() : resolved;
}

export function computeFileSha256Streaming(filePath: string): Promise<string> {
  return new Promise((resolve, reject) => {
    const hash = crypto.createHash('sha256');
    const stream = fs.createReadStream(filePath);
    stream.on('data', (chunk) => hash.update(chunk));
    stream.on('error', reject);
    stream.on('end', () => resolve(hash.digest('hex').toLowerCase()));
  });
}

function loadFingerprintCache(cacheFilePath?: string): FingerprintCacheFile {
  const empty: FingerprintCacheFile = { schemaVersion: 1, entries: Object.create(null) };
  if (!cacheFilePath || !fs.existsSync(cacheFilePath)) {
    return empty;
  }
  try {
    const raw = fs.readFileSync(cacheFilePath, 'utf-8');
    const parsed = JSON.parse(raw);
    if (parsed && typeof parsed === 'object' && parsed.entries && typeof parsed.entries === 'object') {
      const entries: Record<string, CacheEntry> = Object.create(null);
      for (const [k, v] of Object.entries(parsed.entries as Record<string, any>)) {
        if (
          v &&
          typeof v === 'object' &&
          typeof v.sha256 === 'string' &&
          typeof v.fileSize === 'number' &&
          typeof v.mtimeMs === 'number' &&
          typeof v.buildKey === 'string' &&
          isValidBuildKey(v.buildKey)
        ) {
          entries[k] = {
            sha256: v.sha256,
            fileSize: v.fileSize,
            mtimeMs: v.mtimeMs,
            buildKey: v.buildKey,
            updatedAtUtc: typeof v.updatedAtUtc === 'string' ? v.updatedAtUtc : '',
          };
        }
      }
      return { schemaVersion: 1, entries };
    }
  } catch (err: any) {
    console.warn(`[BuildFingerprint] Resetting corrupt cache (${cacheFilePath}): ${err?.message || err}`);
  }
  return empty;
}

function saveFingerprintCache(cacheFilePath: string, cache: FingerprintCacheFile): void {
  const dir = path.dirname(cacheFilePath);
  fs.mkdirSync(dir, { recursive: true });
  const tmpPath = `${cacheFilePath}.${process.pid}.tmp`;
  const fd = fs.openSync(tmpPath, 'w', 0o600);
  try {
    fs.writeFileSync(fd, JSON.stringify(cache, null, 2), 'utf-8');
    fs.fsyncSync(fd);
  } finally {
    fs.closeSync(fd);
  }
  fs.renameSync(tmpPath, cacheFilePath);
}

export async function computeBuildFingerprint(
  exePath: string,
  cacheFilePath?: string
): Promise<BuildFingerprint> {
  if (!exePath || typeof exePath !== 'string') {
    throw new Error('Invalid executable path for fingerprinting');
  }
  let canonical = path.resolve(exePath);
  try {
    canonical = fs.realpathSync.native(canonical);
  } catch {}

  const stat = await fs.promises.stat(canonical);
  if (!stat.isFile()) {
    throw new Error(`Expected file for build fingerprinting: ${canonical}`);
  }

  const normalizedKey = process.platform === 'win32' ? canonical.toLowerCase() : canonical;
  const cache = loadFingerprintCache(cacheFilePath);
  const cached = cache.entries[normalizedKey];

  if (
    cached &&
    cached.fileSize === stat.size &&
    Math.abs(cached.mtimeMs - stat.mtimeMs) < 0.001 &&
    isValidBuildKey(cached.buildKey)
  ) {
    return {
      exePath: canonical,
      sha256: cached.sha256,
      fileSize: stat.size,
      mtimeMs: stat.mtimeMs,
      buildKey: cached.buildKey,
      fromCache: true,
    };
  }

  const sha256 = await computeFileSha256Streaming(canonical);
  const buildKey = `${sha256}:${stat.size}`;
  if (!isValidBuildKey(buildKey)) {
    throw new Error(`Computed invalid buildKey: ${buildKey}`);
  }

  if (cacheFilePath) {
    cache.entries[normalizedKey] = {
      sha256,
      fileSize: stat.size,
      mtimeMs: stat.mtimeMs,
      buildKey,
      updatedAtUtc: new Date().toISOString(),
    };
    try {
      saveFingerprintCache(cacheFilePath, cache);
    } catch (err: any) {
      console.warn(`[BuildFingerprint] Failed to persist cache: ${err?.message || err}`);
    }
  }

  return {
    exePath: canonical,
    sha256,
    fileSize: stat.size,
    mtimeMs: stat.mtimeMs,
    buildKey,
    fromCache: false,
  };
}
