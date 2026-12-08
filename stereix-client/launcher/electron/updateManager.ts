import { app, ipcMain, shell } from 'electron';
import * as path from 'path';
import * as fs from 'fs';
import { assertTrustedIpcSender } from './utils';
import {
  OTA_PINNED_PUBLIC_KEY,
  OTA_PINNED_ROOT_PUBLIC_KEY,
  DelegatedKeyEntry,
  KeysBundle,
  UpdateManifest,
  PersistedOtaState,
  CurrentVersionPointer,
  OtaTrustStateStore,
  compareSemver,
  getCanonicalKeysBundleData,
  getCanonicalManifestData,
  installVerifiedOtaBundle,
  parseSemver,
  readCurrentVersionPointer,
  resolveDelegatedPublicKey,
  rollbackToPreviousVersion,
  verifyKeysBundle,
  verifyManifestFreshnessAndTrust,
  verifyManifestSignature,
} from './tufOta';

export {
  OTA_PINNED_PUBLIC_KEY,
  OTA_PINNED_ROOT_PUBLIC_KEY,
  DelegatedKeyEntry,
  KeysBundle,
  UpdateManifest,
  PersistedOtaState,
  CurrentVersionPointer,
  compareSemver,
  getCanonicalKeysBundleData,
  getCanonicalManifestData,
  parseSemver,
  resolveDelegatedPublicKey,
  verifyKeysBundle,
  verifyManifestFreshnessAndTrust,
  verifyManifestSignature,
};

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

const MANIFEST_URLS = [
  'https://stereix-engine.pages.dev/updates/manifest.json',
  'https://raw.githubusercontent.com/sathishssj3/Stereix-Engine/main/updates/manifest.json',
  'https://raw.githubusercontent.com/sathishssj3/Stereix-Engine-Releases/main/updates/manifest.json',
  'https://cdn.jsdelivr.net/gh/sathishssj3/Stereix-Engine@main/updates/manifest.json',
  'https://fastly.jsdelivr.net/gh/sathishssj3/Stereix-Engine@main/updates/manifest.json',
  'https://nexvr-engine.pages.dev/updates/manifest.json',
  'https://raw.githubusercontent.com/sathishssj3/NexVR-Engine/main/updates/manifest.json',
  'https://raw.githubusercontent.com/sathishssj3/NexVR-Engine-Releases/main/updates/manifest.json',
];

function getUserDataDir(): string {
  return app?.getPath
    ? app.getPath('userData')
    : path.join(process.env.APPDATA || process.cwd(), 'Stereix Engine');
}

export function getUpdatesDir(): string {
  const dir = path.join(getUserDataDir(), 'updates');
  if (!fs.existsSync(dir)) {
    fs.mkdirSync(dir, { recursive: true });
  }
  return dir;
}

export function getTrustStatePath(): string {
  // Stored outside updates/ so clearing updates/ cannot reset persisted anti-rollback state
  return path.join(getUserDataDir(), 'ota_trust_state.json');
}

export function getAppVersion(): string {
  if (app?.getVersion) {
    try {
      const v = app.getVersion();
      if (v) return v;
    } catch {}
  }
  try {
    const pkgPath = path.join(__dirname, '..', 'package.json');
    if (fs.existsSync(pkgPath)) {
      const pkg = JSON.parse(fs.readFileSync(pkgPath, 'utf-8'));
      if (pkg.version) return pkg.version;
    }
  } catch {}
  try {
    const rootPkgPath = path.join(process.cwd(), 'package.json');
    if (fs.existsSync(rootPkgPath)) {
      const pkg = JSON.parse(fs.readFileSync(rootPkgPath, 'utf-8'));
      if (pkg.version) return pkg.version;
    }
  } catch {}
  return '0.1.29';
}

function verifyStoredLocalManifest(manifest: UpdateManifest, updatesDir: string): boolean {
  if (manifest.schemaVersion === 2) {
    const keysPath = path.join(updatesDir, 'keys.json');
    if (!fs.existsSync(keysPath)) return false;
    try {
      const bundle = JSON.parse(fs.readFileSync(keysPath, 'utf-8')) as KeysBundle;
      const rootRes = verifyKeysBundle(bundle, OTA_PINNED_ROOT_PUBLIC_KEY, Date.now(), 1);
      if (!rootRes.ok) return false;
      const keyRes = resolveDelegatedPublicKey(bundle, manifest.keyId || '', 'targets', Date.now());
      if (!keyRes.ok || !keyRes.publicKeyPem) return false;
      return verifyManifestSignature(manifest, keyRes.publicKeyPem);
    } catch {
      return false;
    }
  }
  return verifyManifestSignature(manifest);
}

export function getLocalManifest(): UpdateManifest | null {
  try {
    const updatesDir = getUpdatesDir();
    const file = path.join(updatesDir, 'installed_manifest.json');
    if (fs.existsSync(file)) {
      const manifest = JSON.parse(fs.readFileSync(file, 'utf-8')) as UpdateManifest;
      if (manifest && verifyStoredLocalManifest(manifest, updatesDir)) {
        return manifest;
      }
      console.warn('[SECURITY] Local installed_manifest.json failed cryptographic signature check. Rejecting untrusted manifest.');
      return null;
    }
    const legacy = path.join(updatesDir, 'manifest.json');
    if (fs.existsSync(legacy)) {
      const manifest = JSON.parse(fs.readFileSync(legacy, 'utf-8')) as UpdateManifest;
      if (manifest && verifyStoredLocalManifest(manifest, updatesDir)) {
        return manifest;
      }
      console.warn('[SECURITY] Local legacy manifest.json failed cryptographic signature check. Rejecting untrusted manifest.');
      return null;
    }
  } catch {}
  return null;
}

export function purgeStaleOtaCacheIfAppNewer(): void {
  try {
    const local = getLocalManifest();
    const appVer = getAppVersion();
    if (!appVer) return;

    const updatesDir = getUpdatesDir();
    const profilesDir = path.join(updatesDir, 'profiles');
    const shadersDir = path.join(updatesDir, 'shaders');
    const versionsDir = path.join(updatesDir, 'versions');
    const filesToPurge = [
      'vrinject.dll',
      'vr-inject-cli.exe',
      'onnxruntime.dll',
      'DirectML.dll',
      'openxr_loader.dll',
      'vrinject.json',
      'installed_manifest.json',
      'manifest.json',
      'keys.json',
      'current.json',
    ];

    // HIGH-10: Also detect unverified/tampered OTA artifacts when local manifest is missing or failed signature verification
    const hasUntrustedArtifacts = !local && (
      filesToPurge.some(f => fs.existsSync(path.join(updatesDir, f))) ||
      fs.existsSync(shadersDir) ||
      fs.existsSync(profilesDir) ||
      fs.existsSync(versionsDir)
    );

    // If in dev mode, if local cached OTA belongs to an older version than the installed app,
    // or if unverified/tampered OTA files exist without a valid signed manifest, purge the cache.
    if ((!app?.isPackaged) || (local && compareSemver(appVer, local.engineVersion) > 0) || hasUntrustedArtifacts) {
      console.info(`[UpdateManager] Purging stale/untrusted OTA cache (devMode=${!app?.isPackaged}, appVer=${appVer}, localVer=${local?.engineVersion}, untrusted=${hasUntrustedArtifacts}).`);
      for (const f of filesToPurge) {
        const fp = path.join(updatesDir, f);
        if (fs.existsSync(fp)) {
          try { fs.unlinkSync(fp); } catch {}
        }
      }
      for (const d of [shadersDir, profilesDir, versionsDir]) {
        if (fs.existsSync(d)) {
          try { fs.rmSync(d, { recursive: true, force: true }); } catch {}
        }
      }
      // Clean up any leftover staging directories from interrupted updates
      try {
        for (const entry of fs.readdirSync(updatesDir)) {
          if (entry.startsWith('.staging_')) {
            fs.rmSync(path.join(updatesDir, entry), { recursive: true, force: true });
          }
        }
      } catch {}
    }
  } catch (err) {
    console.warn('[UpdateManager] Error during stale OTA cache check:', err);
  }
}

// Purge obsolete OTA cache on Electron main-process startup only (never wipe real AppData during unit/static test imports)
if (app && typeof app.getPath === 'function') {
  purgeStaleOtaCacheIfAppNewer();
}

async function fetchWithTimeout(url: string, timeoutMs = 8000): Promise<Response> {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), timeoutMs);
  try {
    const separator = url.includes('?') ? '&' : '?';
    const cacheBustedUrl = `${url}${separator}_t=${Date.now()}`;
    const res = await fetch(cacheBustedUrl, {
      cache: 'no-store',
      headers: {
        'User-Agent': 'Stereix-Launcher',
        'Cache-Control': 'no-cache, no-store, must-revalidate',
        'Pragma': 'no-cache',
      },
      signal: controller.signal,
    });
    return res;
  } finally {
    clearTimeout(timer);
  }
}

async function fetchRemoteManifest(
  persistedState: PersistedOtaState,
  currentAppVersion: string
): Promise<{
  manifest?: UpdateManifest;
  keysBundle?: KeysBundle | null;
  baseUrl?: string;
  securityError?: string;
}> {
  let lastSecurityError: string | undefined;

  for (const url of MANIFEST_URLS) {
    try {
      console.info(`[UpdateManager] Checking update channel: ${url}`);
      const res = await fetchWithTimeout(url, 15000);
      if (res.status === 404) {
        continue;
      }
      if (!res.ok) {
        throw new Error(`HTTP ${res.status}`);
      }
      const manifest = (await res.json()) as UpdateManifest;
      const baseUrl = url.substring(0, url.lastIndexOf('/') + 1);

      let keysBundle: KeysBundle | null = null;
      if (manifest?.schemaVersion === 2) {
        try {
          const keysRes = await fetchWithTimeout(`${baseUrl}keys.json`, 15000);
          if (keysRes.ok) {
            keysBundle = (await keysRes.json()) as KeysBundle;
          }
        } catch {}
      }

      // M3.1 / M3.2 / HIGH-10: Verify Root->Targets trust, expiresAt, and anti-rollback floor inside mirror loop
      const check = verifyManifestFreshnessAndTrust(manifest, {
        pinnedRootPublicKeyPem: OTA_PINNED_ROOT_PUBLIC_KEY,
        keysBundle,
        persistedState,
        currentAppVersion,
      });
      if (!check.ok) {
        lastSecurityError = check.error || check.code || 'Invalid manifest';
        console.warn(`[UpdateManager] Mirror ${url} failed security/freshness check (${lastSecurityError}); failing over to next mirror.`);
        continue;
      }

      return { manifest, keysBundle, baseUrl };
    } catch (err: any) {
      console.warn(`[UpdateManager] Channel fetch failed for ${url}:`, err?.message || err);
    }
  }
  return { securityError: lastSecurityError };
}

async function fetchFileBytesWithFallback(fileName: string, baseUrls: string[]): Promise<Buffer> {
  let lastErr: Error | null = null;
  const normalizedFile = fileName.replace(/\\/g, '/');
  for (const base of baseUrls) {
    const fileUrl = `${base.replace(/\/+$/, '')}/${normalizedFile}`;
    try {
      const res = await fetchWithTimeout(fileUrl, 30000);
      if (!res.ok) {
        throw new Error(`HTTP ${res.status} from ${fileUrl}`);
      }
      return Buffer.from(await res.arrayBuffer());
    } catch (err: any) {
      lastErr = err;
      console.warn(`[UpdateManager] Failed downloading ${fileName} from ${base}:`, err?.message || err);
    }
  }
  throw lastErr || new Error(`Failed to download ${fileName}`);
}

function getRollbackMeta(updatesDir: string): { previousVersion: string | null; canRollback: boolean } {
  const ptr = readCurrentVersionPointer(updatesDir);
  if (!ptr || !ptr.previousVersion) {
    return { previousVersion: null, canRollback: false };
  }
  const hasSnapshot = fs.existsSync(path.join(updatesDir, 'versions', ptr.previousVersion, 'manifest.json'));
  return {
    previousVersion: ptr.previousVersion,
    canRollback: hasSnapshot,
  };
}

export async function checkForEngineHotfix(): Promise<UpdateStatus> {
  const appVer = getAppVersion();
  const updatesDir = getUpdatesDir();
  const trustStatePath = getTrustStatePath();
  const trustStore = new OtaTrustStateStore(trustStatePath);
  const persistedState = trustStore.load(appVer);

  try {
    const remoteData = await fetchRemoteManifest(persistedState, appVer);
    if (!remoteData.manifest || !remoteData.baseUrl) {
      const local = getLocalManifest();
      const rb = getRollbackMeta(updatesDir);
      const fallbackVer = local?.engineVersion || appVer;
      return {
        checking: false,
        hasUpdate: false,
        updated: !!local,
        version: fallbackVer,
        ...rb,
        changelog: local?.changelog,
        features: local?.features,
        fixes: local?.fixes,
        error: remoteData.securityError
          ? `Security rejection: ${remoteData.securityError}`
          : 'Unable to connect to update servers. Please check your network connection.',
      };
    }

    const { manifest: remote, keysBundle, baseUrl } = remoteData;
    const local = getLocalManifest();
    const activeVersion = local?.engineVersion || appVer;
    const versionComp = compareSemver(remote.engineVersion, activeVersion);

    if (versionComp < 0) {
      const rb = getRollbackMeta(updatesDir);
      return {
        checking: false,
        hasUpdate: false,
        updated: !!local,
        version: activeVersion,
        ...rb,
        changelog: local?.changelog || 'Bundled release is up-to-date',
        features: local?.features,
        fixes: local?.fixes,
      };
    }

    if (versionComp === 0) {
      const activeTimestamp = local?.timestamp || 0;
      if (!local || remote.timestamp <= activeTimestamp) {
        const rb = getRollbackMeta(updatesDir);
        return {
          checking: false,
          hasUpdate: false,
          updated: !!local,
          version: activeVersion,
          ...rb,
          changelog: local?.changelog || remote.changelog || 'Bundled release is up-to-date',
          features: local?.features || remote.features,
          fixes: local?.fixes || remote.fixes,
        };
      }
    }

    const candidateBases = [
      baseUrl,
      'https://cdn.jsdelivr.net/gh/sathishssj3/Stereix-Engine@main/updates/',
      'https://fastly.jsdelivr.net/gh/sathishssj3/Stereix-Engine@main/updates/',
      'https://raw.githubusercontent.com/sathishssj3/Stereix-Engine/main/updates/',
      'https://raw.githubusercontent.com/sathishssj3/Stereix-Engine-Releases/main/updates/',
      'https://cdn.jsdelivr.net/gh/sathishssj3/NexVR-Engine@main/updates/',
      'https://fastly.jsdelivr.net/gh/sathishssj3/NexVR-Engine@main/updates/',
      'https://raw.githubusercontent.com/sathishssj3/NexVR-Engine/main/updates/',
      'https://raw.githubusercontent.com/sathishssj3/NexVR-Engine-Releases/main/updates/',
    ];

    const installRes = await installVerifiedOtaBundle({
      updatesDir,
      trustStatePath,
      manifest: remote,
      keysBundle,
      currentAppVersion: appVer,
      fetchFileBytes: (relFile) => fetchFileBytesWithFallback(relFile, candidateBases),
    });

    if (!installRes.ok) {
      throw new Error(installRes.error || installRes.code || 'OTA staging verification failed');
    }

    const rb = getRollbackMeta(updatesDir);
    return {
      checking: false,
      hasUpdate: true,
      updated: true,
      version: remote.engineVersion,
      ...rb,
      changelog: remote.changelog,
      features: remote.features,
      fixes: remote.fixes,
    };
  } catch (err: any) {
    console.warn('[UpdateManager] Hotfix check encountered an error:', err.message);
    const local = getLocalManifest();
    const rb = getRollbackMeta(updatesDir);
    return {
      checking: false,
      hasUpdate: false,
      updated: !!local,
      version: local?.engineVersion || appVer,
      ...rb,
      changelog: local?.changelog,
      features: local?.features,
      fixes: local?.fixes,
      error: err.message,
    };
  }
}

export function rollbackEngineHotfix() {
  return rollbackToPreviousVersion({
    updatesDir: getUpdatesDir(),
    trustStatePath: getTrustStatePath(),
    pinnedRootPublicKeyPem: OTA_PINNED_ROOT_PUBLIC_KEY,
    currentAppVersion: getAppVersion(),
  });
}

// IPC Handlers
if (ipcMain) {
  ipcMain.handle('update:check', async (event) => {
    assertTrustedIpcSender(event);
    return await checkForEngineHotfix();
  });

  ipcMain.handle('update:getStatus', async (event) => {
    assertTrustedIpcSender(event);
    const updatesDir = getUpdatesDir();
    const local = getLocalManifest();
    const appVer = getAppVersion();
    const ptr = readCurrentVersionPointer(updatesDir);
    const rb = getRollbackMeta(updatesDir);
    const effectiveVersion =
      ptr?.activeVersion ||
      ((local && compareSemver(local.engineVersion, appVer) > 0) ? local.engineVersion : appVer);
    return {
      version: effectiveVersion,
      ...rb,
      timestamp: local?.timestamp || 0,
      changelog: local?.changelog || '',
      features: local?.features || [],
      fixes: local?.fixes || [],
    };
  });

  ipcMain.handle('update:rollback', async (event) => {
    assertTrustedIpcSender(event);
    return rollbackEngineHotfix();
  });

  ipcMain.handle('update:openFolder', async (event) => {
    assertTrustedIpcSender(event);
    const dir = getUpdatesDir();
    if (shell?.openPath) shell.openPath(dir);
  });
}
