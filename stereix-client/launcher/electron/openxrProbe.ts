import * as child_process from 'child_process';
import * as fs from 'fs';
import * as path from 'path';
import * as util from 'util';

const execFileAsync = util.promisify(child_process.execFile);

export interface OpenXrRuntimeManifestInfo {
  fileFormatVersion: string;
  runtimeName: string;
  libraryBasename: string;
  vendor: 'Oculus' | 'SteamVR' | 'VirtualDesktop' | 'WMR' | 'MetaSimulator' | 'Other' | 'Unknown';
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
  runtime: OpenXrRuntimeManifestInfo;
  apiLayers: OpenXrApiLayerInfo[];
  warnings: string[];
}

export function redactDiagnosticText(input: string, extraSecrets: string[] = []): string {
  let out = String(input || '');
  if (!out) return out;

  // 1. Strip credentials, Discord webhooks, Bearer/API tokens, and emails first
  out = out.replace(/https:\/\/(?:canary\.|ptb\.)?(?:discord(?:app)?\.com)\/api\/webhooks\/\S+/gi, '[REDACTED_WEBHOOK]');
  out = out.replace(/(Bearer\s+)[A-Za-z0-9._\-+/=]+/gi, '$1[REDACTED_TOKEN]');
  out = out.replace(/\b(re|ghp|gho|ghu|ghs|sk|pk)_[A-Za-z0-9_\-]{6,}/g, '[REDACTED_TOKEN]');
  out = out.replace(/[A-Za-z0-9._%+\-]+@[A-Za-z0-9.\-]+\.[A-Za-z]{2,}/g, '[REDACTED_EMAIL]');

  // 2. Redact Windows drive paths (preserve final basename for debugging clarity)
  out = out.replace(/[A-Za-z]:\\(?:[^\\/:*?"<>|\r\n\s'"]+\\)+([^\\/:*?"<>|\r\n\s'"]+)/g, '[REDACTED_PATH]\\$1');
  // Redact UNC paths
  out = out.replace(/\\\\[^\s"'\\]+\\(?:[^\\/:*?"<>|\r\n\s'"]+\\)+([^\\/:*?"<>|\r\n\s'"]+)/g, '[REDACTED_UNC]\\$1');
  // Redact POSIX home/user paths
  out = out.replace(/\/(?:Users|home)\/[^/\s'"]+(?:\/[^\s'"]*)*/g, '[REDACTED_HOME]');

  // 3. Redact explicit PIDs
  out = out.replace(/\b(PID\s+)(\d+)\b/gi, '$1[REDACTED]');
  out = out.replace(/\b(pid\s*[:=]\s*)(\d+)\b/gi, '$1[REDACTED]');

  // 4. Redact current Windows username / hostname / explicit caller secrets
  const sensitiveTerms = [
    process.env.USERNAME || '',
    process.env.USER || '',
    process.env.COMPUTERNAME || '',
    ...extraSecrets,
  ].filter((t) => typeof t === 'string' && t.trim().length >= 3);

  for (const term of sensitiveTerms) {
    const escaped = term.trim().replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
    out = out.replace(new RegExp(escaped, 'gi'), '[REDACTED_USER]');
  }

  return out;
}

export function inferOpenXrVendor(nameOrPath: string): OpenXrRuntimeManifestInfo['vendor'] {
  const lower = String(nameOrPath || '').toLowerCase();
  if (!lower) return 'Unknown';
  if (lower.includes('meta_openxr_simulator') || lower.includes('metaxrsimulator')) return 'MetaSimulator';
  if (lower.includes('oculus')) return 'Oculus';
  if (lower.includes('steamvr')) return 'SteamVR';
  if (lower.includes('virtualdesktop') || lower.includes('vdxr')) return 'VirtualDesktop';
  if (lower.includes('mixedreality') || lower.includes('wmr')) return 'WMR';
  return 'Other';
}

export function parseOpenXrManifestJson(
  rawJson: string,
  manifestPath: string
): OpenXrRuntimeManifestInfo {
  const manifestBase = manifestPath ? path.basename(manifestPath) : '';
  try {
    const parsed = JSON.parse(rawJson);
    const rt = parsed?.runtime || {};
    const libPath = typeof rt.library_path === 'string' ? rt.library_path : '';
    const runtimeName = typeof rt.name === 'string' && rt.name.trim()
      ? rt.name.trim()
      : manifestBase.replace(/\.json$/i, '');
    return {
      fileFormatVersion: typeof parsed?.file_format_version === 'string' ? parsed.file_format_version : 'unknown',
      runtimeName: redactDiagnosticText(runtimeName),
      libraryBasename: libPath ? path.basename(libPath) : '',
      vendor: inferOpenXrVendor(`${runtimeName} ${manifestBase} ${libPath}`),
    };
  } catch {
    return {
      fileFormatVersion: 'invalid',
      runtimeName: manifestBase ? redactDiagnosticText(manifestBase) : 'Unknown',
      libraryBasename: '',
      vendor: inferOpenXrVendor(manifestBase),
    };
  }
}

export function parseOpenXrApiLayersRegistryOutput(
  regStdout: string
): Array<{ manifestPath: string; enabled: boolean }> {
  const entries: Array<{ manifestPath: string; enabled: boolean }> = [];
  for (const rawLine of String(regStdout || '').split(/\r?\n/)) {
    const line = rawLine.trim();
    if (!line || line.startsWith('HKEY_')) continue;
    const m = line.match(/^(.+?)\s+REG_DWORD\s+0x([0-9a-fA-F]+)/i);
    if (!m) continue;
    const manifestPath = m[1].trim();
    const disabledVal = Number.parseInt(m[2], 16);
    if (manifestPath) {
      entries.push({
        manifestPath,
        enabled: Number.isFinite(disabledVal) ? disabledVal === 0 : false,
      });
    }
  }
  return entries;
}

export function parseOpenXrLayerManifestJson(
  rawJson: string,
  manifestPath: string,
  enabled: boolean,
  layerType: 'Implicit' | 'Explicit'
): OpenXrApiLayerInfo {
  const base = path.basename(manifestPath);
  try {
    const parsed = JSON.parse(rawJson);
    const layer = parsed?.api_layer || {};
    return {
      name: redactDiagnosticText(typeof layer.name === 'string' ? layer.name : base),
      apiVersion: typeof layer.api_version === 'string' ? layer.api_version : 'unknown',
      implementationVersion:
        typeof layer.implementation_version === 'string' ? layer.implementation_version : 'unknown',
      enabled,
      layerType,
      manifestBasename: redactDiagnosticText(base),
    };
  } catch {
    return {
      name: redactDiagnosticText(base),
      apiVersion: 'unknown',
      implementationVersion: 'unknown',
      enabled,
      layerType,
      manifestBasename: redactDiagnosticText(base),
    };
  }
}

async function queryRegValue(keyPath: string, valueName?: string): Promise<string> {
  const args = valueName ? ['query', keyPath, '/v', valueName] : ['query', keyPath];
  const { stdout } = await execFileAsync('reg.exe', args, {
    encoding: 'utf-8',
    timeout: 3000,
    windowsHide: true,
  });
  return stdout;
}

export async function probeOpenXrCapabilities(): Promise<OpenXrProbeReport> {
  const warnings: string[] = [];
  let activeRuntimeSource: OpenXrProbeReport['activeRuntimeSource'] = 'None';
  let activeManifestPath = '';

  const envRuntime = (process.env.XR_RUNTIME_JSON || '').trim();
  if (envRuntime) {
    activeRuntimeSource = 'XR_RUNTIME_JSON';
    activeManifestPath = envRuntime;
  } else {
    try {
      const regOut = await queryRegValue('HKLM\\SOFTWARE\\Khronos\\OpenXR\\1', 'ActiveRuntime');
      const m = regOut.match(/ActiveRuntime\s+REG_(?:EXPAND_)?SZ\s+(.+)/i);
      if (m && m[1]) {
        activeRuntimeSource = 'Registry';
        activeManifestPath = m[1].trim();
      }
    } catch {
      warnings.push('No ActiveRuntime registry entry found under HKLM\\SOFTWARE\\Khronos\\OpenXR\\1');
    }
  }

  let runtime: OpenXrRuntimeManifestInfo = {
    fileFormatVersion: 'unknown',
    runtimeName: 'None',
    libraryBasename: '',
    vendor: 'Unknown',
  };

  if (activeManifestPath) {
    if (fs.existsSync(activeManifestPath)) {
      try {
        const raw = fs.readFileSync(activeManifestPath, 'utf-8');
        runtime = parseOpenXrManifestJson(raw, activeManifestPath);
      } catch {
        warnings.push(`Unable to read active OpenXR manifest ${path.basename(activeManifestPath)}`);
      }
    } else {
      warnings.push(`Active OpenXR manifest missing on disk: ${path.basename(activeManifestPath)}`);
      runtime.vendor = inferOpenXrVendor(activeManifestPath);
    }
  }

  const apiLayers: OpenXrApiLayerInfo[] = [];
  for (const [layerType, regKey] of [
    ['Implicit', 'HKLM\\SOFTWARE\\Khronos\\OpenXR\\1\\ApiLayers\\Implicit'],
    ['Explicit', 'HKLM\\SOFTWARE\\Khronos\\OpenXR\\1\\ApiLayers\\Explicit'],
  ] as const) {
    try {
      const regOut = await queryRegValue(regKey);
      const entries = parseOpenXrApiLayersRegistryOutput(regOut);
      for (const entry of entries) {
        if (fs.existsSync(entry.manifestPath)) {
          try {
            const raw = fs.readFileSync(entry.manifestPath, 'utf-8');
            apiLayers.push(parseOpenXrLayerManifestJson(raw, entry.manifestPath, entry.enabled, layerType));
            continue;
          } catch {}
        }
        apiLayers.push({
          name: redactDiagnosticText(path.basename(entry.manifestPath)),
          apiVersion: 'unknown',
          implementationVersion: 'unknown',
          enabled: entry.enabled,
          layerType,
          manifestBasename: redactDiagnosticText(path.basename(entry.manifestPath)),
        });
      }
    } catch {}
  }

  return {
    schemaVersion: 1,
    probedAtUtc: new Date().toISOString(),
    activeRuntimeSource,
    runtimeManifestBasename: activeManifestPath ? redactDiagnosticText(path.basename(activeManifestPath)) : '',
    runtime,
    apiLayers,
    warnings: warnings.map((w) => redactDiagnosticText(w)),
  };
}
