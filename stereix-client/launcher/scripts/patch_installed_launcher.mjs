import * as fs from 'fs';
import * as path from 'path';
import * as os from 'os';
import { execSync } from 'child_process';
import asar from '@electron/asar';
import { fileURLToPath } from 'url';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);
const launcherDir = path.resolve(__dirname, '..');

const candidateDirs = [
  path.join(process.env.LOCALAPPDATA || path.join(os.homedir(), 'AppData', 'Local'), 'Programs', 'Stereix Engine'),
  path.join(process.env.LOCALAPPDATA || path.join(os.homedir(), 'AppData', 'Local'), 'Programs', 'launcher'),
  path.join(process.env.LOCALAPPDATA || path.join(os.homedir(), 'AppData', 'Local'), 'Programs', 'NexVR Engine'),
  path.join(process.env.PROGRAMFILES || 'C:\\Program Files', 'Stereix Engine'),
  path.join(process.env.PROGRAMFILES || 'C:\\Program Files', 'NexVR Engine'),
];

let installedAppDir = candidateDirs.find(d => fs.existsSync(path.join(d, 'resources', 'app.asar')));
let installedResourcesDir = installedAppDir ? path.join(installedAppDir, 'resources') : '';
let installedAsarPath = installedResourcesDir ? path.join(installedResourcesDir, 'app.asar') : '';

console.log(`[PatchLauncher] Target installed app: ${installedAppDir || 'None found'}`);
console.log(`[PatchLauncher] Target app.asar: ${installedAsarPath || 'None found'}`);

if (!installedAsarPath || !fs.existsSync(installedAsarPath)) {
  console.log(`[PatchLauncher] Notice: Installed app.asar not found (likely running from source in dev mode). Skipping asar sync.`);
  process.exit(0);
}

// HIGH-01 Warning: Repacking app.asar in place invalidates Electron Embedded ASAR Integrity Validation
console.warn('[PatchLauncher] WARNING: Production builds enable Electron EnableEmbeddedAsarIntegrityValidation.');
console.warn('[PatchLauncher] Modifying app.asar in-place will fail ASAR integrity verification on fuse-hardened builds.');
console.warn('[PatchLauncher] For fuse-hardened packaged builds, rebuild the installer via `npm run pack` instead.');

// 1. Kill any running Stereix / NexVR Engine instance so file handles are unlocked
try {
  if (process.platform === 'win32') {
    execSync('taskkill /F /IM "Stereix Engine.exe" /T 2>nul', { stdio: 'ignore' });
    execSync('taskkill /F /IM "NexVR Engine.exe" /T 2>nul', { stdio: 'ignore' });
    execSync('taskkill /F /IM electron.exe /T 2>nul', { stdio: 'ignore' });
    console.log('[PatchLauncher] Terminated running engine/electron processes to unlock files.');
  }
} catch {}

// Wait 500ms for OS to release file lock
await new Promise(r => setTimeout(r, 500));

// 2. Extract installed app.asar to temporary directory
const tempExtractDir = path.join(os.tmpdir(), `stereix_asar_patch_${Date.now()}`);
fs.mkdirSync(tempExtractDir, { recursive: true });
console.log(`[PatchLauncher] Extracting existing app.asar to ${tempExtractDir}...`);
asar.extractAll(installedAsarPath, tempExtractDir);

// 3. Overwrite frontend-dist with the latest build
const srcFrontendDist = path.join(launcherDir, 'frontend-dist');
const dstFrontendDist = path.join(tempExtractDir, 'frontend-dist');
console.log(`[PatchLauncher] Copying latest frontend-dist from ${srcFrontendDist}...`);
fs.cpSync(srcFrontendDist, dstFrontendDist, { recursive: true, force: true });

// 4. Overwrite electron-dist with the latest build
const srcElectronDist = path.join(launcherDir, 'electron-dist');
const dstElectronDist = path.join(tempExtractDir, 'electron-dist');
console.log(`[PatchLauncher] Copying latest electron-dist from ${srcElectronDist}...`);
fs.cpSync(srcElectronDist, dstElectronDist, { recursive: true, force: true });

// 5. Overwrite package.json
const srcPkg = path.join(launcherDir, 'package.json');
const dstPkg = path.join(tempExtractDir, 'package.json');
fs.copyFileSync(srcPkg, dstPkg);

// 6. Repack into installed app.asar (with backup)
const backupAsarPath = path.join(installedResourcesDir, `app.asar.bak_${Date.now()}`);
console.log(`[PatchLauncher] Backing up previous asar to ${backupAsarPath}...`);
fs.copyFileSync(installedAsarPath, backupAsarPath);

console.log(`[PatchLauncher] Repacking new asar to ${installedAsarPath}...`);
await asar.createPackage(tempExtractDir, installedAsarPath);

// 7. Synchronize native engine binaries & assets to installed resources
const rootDir = path.resolve(launcherDir, '..', '..');
const updatesDir = path.join(
  process.env.APPDATA || path.join(os.homedir(), 'AppData', 'Roaming'),
  'Stereix Engine',
  'updates'
);

const binariesToSync = ['vrinject.dll', 'vr-inject-cli.exe'];
for (const bin of binariesToSync) {
  let srcBin = path.join(updatesDir, bin);
  if (!fs.existsSync(srcBin)) {
    srcBin = path.join(rootDir, 'build', 'bin', bin);
  }
  if (fs.existsSync(srcBin)) {
    const dstBin = path.join(installedResourcesDir, bin);
    try {
      fs.copyFileSync(srcBin, dstBin);
      console.log(`[PatchLauncher] Synced native binary ${bin} -> ${dstBin}`);
    } catch (e) {
      console.warn(`[PatchLauncher] Could not copy ${bin}:`, e.message);
    }
  }
}
const reBridgeSrc = path.join(rootDir, 'build', 'bin', 'adapters', 'reengine', 'stereix_re_bridge.dll');
if (fs.existsSync(reBridgeSrc)) {
  const reAdapterDst = path.join(installedResourcesDir, 'adapters', 'reengine');
  fs.mkdirSync(reAdapterDst, { recursive: true });
  try {
    fs.copyFileSync(reBridgeSrc, path.join(reAdapterDst, 'stereix_re_bridge.dll'));
    console.log(`[PatchLauncher] Synced adapters/reengine/stereix_re_bridge.dll -> ${reAdapterDst}`);
  } catch (e) {
    console.warn('[PatchLauncher] Could not copy stereix_re_bridge.dll:', e.message);
  }
}

// 8. Clean up temp folder
try {
  fs.rmSync(tempExtractDir, { recursive: true, force: true });
} catch {}

// 9. Clean up old backups, keeping only the last 2
try {
  const allBackups = fs.readdirSync(installedResourcesDir)
    .filter(f => f.startsWith('app.asar.bak_'))
    .sort()
    .reverse();
  for (const oldBackup of allBackups.slice(2)) {
    fs.unlinkSync(path.join(installedResourcesDir, oldBackup));
  }
} catch {}

console.log('[PatchLauncher] Successfully patched installed Stereix Engine launcher!');
