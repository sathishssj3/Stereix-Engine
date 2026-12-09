import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { createRequire } from 'node:module';

const require = createRequire(import.meta.url);
const {
  computeBuildFingerprint,
  isValidBuildKey,
} = require('../electron-dist/electron/buildFingerprint.js');
const {
  SafeModeStore,
  applySafeModeOverrides,
  extractActiveFeatureNames,
} = require('../electron-dist/electron/safeModeStore.js');
const {
  parseFlightRecorderBuffer,
  classifySessionExit,
  writeAtomicSessionMarker,
  readSessionMarker,
  clearSessionMarker,
  FLIGHT_RECORDER_MAGIC,
  FLIGHT_RECORDER_VERSION,
  FLIGHT_RECORDER_BYTE_SIZE,
} = require('../electron-dist/electron/supervisor.js');
const {
  redactDiagnosticText,
  parseOpenXrManifestJson,
  parseOpenXrApiLayersRegistryOutput,
  parseOpenXrLayerManifestJson,
} = require('../electron-dist/electron/openxrProbe.js');

function makeTempDir(prefix) {
  return fs.mkdtempSync(path.join(os.tmpdir(), prefix));
}

test('M2.1 buildFingerprint caches hit and invalidates on executable change or corrupt cache', async () => {
  const dir = makeTempDir('stereix-m2-fp-');
  try {
    const exePath = path.join(dir, 'sample_game.exe');
    const cachePath = path.join(dir, 'cache.json');
    fs.writeFileSync(exePath, Buffer.from('MZ-initial-game-binary-v1'));

    const first = await computeBuildFingerprint(exePath, cachePath);
    assert.equal(first.fromCache, false);
    assert.equal(isValidBuildKey(first.buildKey), true);
    assert.ok(first.buildKey.endsWith(`:${first.fileSize}`));

    const second = await computeBuildFingerprint(exePath, cachePath);
    assert.equal(second.fromCache, true);
    assert.equal(second.buildKey, first.buildKey);

    // Simulate patched executable (new bytes & size + mtime update)
    fs.writeFileSync(exePath, Buffer.from('MZ-patched-game-binary-v2-longer'));
    const nextTime = new Date(Date.now() + 5000);
    fs.utimesSync(exePath, nextTime, nextTime);

    const third = await computeBuildFingerprint(exePath, cachePath);
    assert.equal(third.fromCache, false);
    assert.notEqual(third.buildKey, first.buildKey);

    // Corrupt cache must self-heal cleanly
    fs.writeFileSync(cachePath, '{invalid json!!!', 'utf-8');
    const fourth = await computeBuildFingerprint(exePath, cachePath);
    assert.equal(fourth.fromCache, false);
    assert.equal(fourth.buildKey, third.buildKey);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('M2.2 parseFlightRecorderBuffer decodes C++ 128-byte POD layout accurately', () => {
  const buf = Buffer.alloc(FLIGHT_RECORDER_BYTE_SIZE);
  buf.writeUInt32LE(FLIGHT_RECORDER_MAGIC, 0);
  buf.writeUInt32LE(FLIGHT_RECORDER_VERSION, 4);
  buf.writeUInt32LE(5150, 8); // pid
  buf.writeUInt32LE(0, 12); // cleanDetach = 0
  buf.writeBigUInt64LE(133800000000000000n, 16); // processCreateTime100ns
  buf.writeUInt32LE(4, 24); // lastStage = HooksInstalling
  buf.writeUInt32LE(11, 28); // failureStage = VehHardwareFault
  buf.writeUInt32LE(3, 32); // stereoTier = AER
  buf.writeUInt32LE(2, 36); // adapterState = Active
  buf.writeBigUInt64LE(0x7n, 40); // activeFeaturesMask
  buf.writeUInt32LE(0xc0000005, 48); // Access Violation
  buf.writeInt32LE(-2005270523, 52); // DXGI_ERROR_DEVICE_REMOVED
  buf.writeBigUInt64LE(9001n, 56); // lastFramePoseId
  buf.writeBigUInt64LE(1760000000000n, 64); // updatedAtUtcMs
  buf.writeUInt32LE(12, 72); // sequence

  const snap = parseFlightRecorderBuffer(buf);
  assert.ok(snap);
  assert.equal(snap.pid, 5150);
  assert.equal(snap.cleanDetach, false);
  assert.equal(snap.processCreateTime100ns, '133800000000000000');
  assert.equal(snap.lastStage, 'HooksInstalling');
  assert.equal(snap.failureStage, 'VehHardwareFault');
  assert.equal(snap.stereoTier, 3);
  assert.equal(snap.adapterState, 2);
  assert.equal(snap.activeFeaturesMask, '0x7');
  assert.equal(snap.lastHardwareExceptionHex, '0xC0000005');
  assert.equal(snap.lastFramePoseId, '9001');
  assert.equal(snap.sequence, 12);

  // Reject bad magic or truncated buffer
  assert.equal(parseFlightRecorderBuffer(Buffer.alloc(64)), null);
  buf.writeUInt32LE(0xdeadbeef, 0);
  assert.equal(parseFlightRecorderBuffer(buf), null);
});

test('M2.3 classifySessionExit separates crashes from manual Task Manager kills', () => {
  for (const crashCode of [0xc0000005, 0xc0000409, 0xc0000374, 0xe06d7363, 0xc000001d]) {
    const cls = classifySessionExit({ exitCode: crashCode, hasMatchingMinidump: false });
    assert.equal(cls.countsAsStrike, true, `Expected strike for 0x${crashCode.toString(16)}`);
    assert.equal(cls.exitClass, 'crash_ntstatus');
  }

  // Signed negative representation of 0xC0000005 also detected
  assert.equal(
    classifySessionExit({ exitCode: -1073741819, hasMatchingMinidump: false }).countsAsStrike,
    true
  );

  // Matching minidump triggers strike even if exit code is null or 1
  const dumpCls = classifySessionExit({ exitCode: 1, hasMatchingMinidump: true });
  assert.equal(dumpCls.countsAsStrike, true);
  assert.equal(dumpCls.exitClass, 'crash_minidump');

  // Task Manager / TerminateProcess kill without minidump or crash breadcrumb gives 0 strikes
  for (const manualCode of [1, 0x40010004, 0xc000013a]) {
    const killCls = classifySessionExit({
      exitCode: manualCode,
      hasMatchingMinidump: false,
      flightRecord: {
        pid: 1234,
        cleanDetach: false,
        processCreateTime100ns: '100',
        lastStageCode: 6,
        lastStage: 'Running',
        failureStageCode: 0,
        failureStage: 'None',
        stereoTier: 3,
        adapterState: 0,
        activeFeaturesMask: '0x2',
        lastHardwareExceptionCode: 0,
        lastHardwareExceptionHex: '',
        lastDeviceRemovedHr: 0,
        lastFramePoseId: '55',
        updatedAtUtcMs: 1,
        sequence: 5,
      },
      expectedPid: 1234,
      expectedCreateTime100ns: '100',
    });
    assert.equal(killCls.countsAsStrike, false, `Manual kill 0x${manualCode.toString(16)} must not strike`);
    assert.equal(killCls.exitClass, 'manual_kill');
  }

  // Normal exit 0 gives 0 strikes
  assert.equal(classifySessionExit({ exitCode: 0, hasMatchingMinidump: false }).exitClass, 'clean_exit');
  assert.equal(classifySessionExit({ exitCode: 0, hasMatchingMinidump: false }).countsAsStrike, false);
});

test('M2.3 SafeModeStore triggers at 2 strikes, resets on patch or 3 clean runs, and heals corruption', () => {
  const dir = makeTempDir('stereix-m2-safemode-');
  try {
    const storePath = path.join(dir, 'safe_mode_store.json');
    const markerPath = path.join(dir, 'active_session.json');
    const buildV1 = `${'a'.repeat(64)}:1000`;
    const buildV2 = `${'b'.repeat(64)}:2000`;

    // Atomic session marker round-trip
    writeAtomicSessionMarker(markerPath, {
      schemaVersion: 1,
      gameId: '999999',
      buildKey: buildV1,
      pid: 4444,
      exeName: 'game.exe',
      installPath: dir,
      activeFeatures: ['core_session', 'layer2_adapter'],
      startedAtUtcMs: Date.now(),
      flightRecorderPath: path.join(dir, 'flight.mmf'),
    });
    assert.equal(readSessionMarker(markerPath)?.pid, 4444);
    clearSessionMarker(markerPath);
    assert.equal(readSessionMarker(markerPath), null);

    const store = new SafeModeStore(storePath);
    const s1 = store.recordStrike(buildV1, '999999', ['core_session', 'layer2_adapter'], {
      exitCodeHex: '0xC0000005',
      lastStage: 'HooksInstalling',
    });
    assert.equal(s1.safeModeActive, false);
    assert.equal(s1.maxStrikeCount, 1);

    const s2 = store.recordStrike(buildV1, '999999', ['layer2_adapter'], {
      exitCodeHex: '0xC0000005',
      lastStage: 'HooksInstalling',
    });
    assert.equal(s2.safeModeActive, true);
    assert.equal(s2.maxStrikeCount, 2);
    assert.match(s2.safeModeReason, /layer2_adapter/);

    // Safe mode overrides force T3/T4 OSR & disable AI/L2/Hands
    const featuresBefore = extractActiveFeatureNames({
      enableLayer2Adapter: true,
      enableNeuralInpainter: true,
      enableHandInteraction: true,
      depthSubmission: true,
    });
    assert.ok(featuresBefore.includes('layer2_adapter'));
    const safeCfg = applySafeModeOverrides({
      stereoModePreference: 'AER',
      enableLayer2Adapter: true,
      enableNeuralInpainter: true,
      aiInpainting: true,
      enableHandInteraction: true,
      depthSubmission: true,
      allowSyntheticFppViewmodel: true,
    });
    assert.equal(safeCfg.stereoModePreference, 'OSR');
    assert.equal(safeCfg.enableLayer2Adapter, false);
    assert.equal(safeCfg.enableNeuralInpainter, false);
    assert.equal(safeCfg.aiInpainting, false);
    assert.equal(safeCfg.enableHandInteraction, false);
    assert.equal(safeCfg.depthSubmission, false);
    assert.equal(safeCfg.allowSyntheticFppViewmodel, false);

    // 3 consecutive clean sessions auto-reset strikes & deactivate Safe Mode
    assert.equal(store.recordCleanSession(buildV1, '999999').safeModeActive, true);
    assert.equal(store.recordCleanSession(buildV1, '999999').safeModeActive, true);
    const afterClean3 = store.recordCleanSession(buildV1, '999999');
    assert.equal(afterClean3.safeModeActive, false);
    assert.equal(afterClean3.maxStrikeCount, 0);

    // Patch reset clears strikes when buildKey changes for same gameId
    store.recordStrike(buildV1, '999999', ['core_session']);
    store.recordStrike(buildV1, '999999', ['core_session']);
    assert.equal(store.getStatus(buildV1, '999999').safeModeActive, true);
    const patchedStatus = store.getStatusForGame('999999', buildV2);
    assert.equal(patchedStatus.safeModeActive, false);
    assert.equal(patchedStatus.maxStrikeCount, 0);

    // Corrupt store recovery resets cleanly to empty
    fs.writeFileSync(storePath, 'corrupt-not-json', 'utf-8');
    const recovered = store.getStatus(buildV2, '999999');
    assert.equal(recovered.safeModeActive, false);
    assert.equal(recovered.recoveredFromCorruption, true);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('M2.5 OpenXR probe parsers and diagnostics redactor strip all paths, PIDs, tokens, and webhooks', () => {
  const rtInfo = parseOpenXrManifestJson(
    JSON.stringify({
      file_format_version: '1.0.0',
      runtime: {
        name: 'Oculus',
        library_path: 'C:\\Program Files\\Oculus\\Support\\oculus-runtime\\LibOVRRT64_1.dll',
      },
    }),
    'C:\\Program Files\\Oculus\\Support\\oculus-runtime\\oculus_openxr_64.json'
  );
  assert.equal(rtInfo.vendor, 'Oculus');
  assert.equal(rtInfo.libraryBasename, 'LibOVRRT64_1.dll');

  const regOut = [
    'HKEY_LOCAL_MACHINE\\SOFTWARE\\Khronos\\OpenXR\\1\\ApiLayers\\Implicit',
    '    C:\\ProgramData\\OpenXR\\XR_APILAYER_NOVENDOR_toolkit.json    REG_DWORD    0x0',
    '    C:\\Users\\Alice\\DisabledLayer\\layer.json    REG_DWORD    0x1',
  ].join('\n');
  const parsedLayers = parseOpenXrApiLayersRegistryOutput(regOut);
  assert.equal(parsedLayers.length, 2);
  assert.equal(parsedLayers[0].enabled, true);
  assert.equal(parsedLayers[1].enabled, false);

  const layerInfo = parseOpenXrLayerManifestJson(
    JSON.stringify({
      file_format_version: '1.0.0',
      api_layer: {
        name: 'XR_APILAYER_NOVENDOR_toolkit',
        api_version: '1.0',
        implementation_version: '1',
      },
    }),
    'C:\\ProgramData\\OpenXR\\XR_APILAYER_NOVENDOR_toolkit.json',
    true,
    'Implicit'
  );
  assert.equal(layerInfo.name, 'XR_APILAYER_NOVENDOR_toolkit');
  assert.equal(layerInfo.enabled, true);

  // Negative redaction test: ensure no user PII, paths, PIDs, tokens, or webhooks survive
  const sensitiveSample = [
    'Launching C:\\Users\\SecretAlice\\Games\\CoolGame\\Binaries\\Win64\\game.exe (PID 98765)',
    'Unc log \\\\WORKSTATION01\\share\\Alice\\vrinject.log pid: 4321',
    'Header Authorization: Bearer superSecretJwtToken.12345 re_live_secret999',
    'Webhook https://discord.com/api/webhooks/123456/verysecretwebhooktoken',
    'Contact alice.secret@example.com for support',
  ].join('\n');

  const redacted = redactDiagnosticText(sensitiveSample, ['SecretAlice', 'WORKSTATION01']);
  assert.equal(redacted.includes('SecretAlice'), false);
  assert.equal(redacted.includes('WORKSTATION01'), false);
  assert.equal(redacted.includes('98765'), false);
  assert.equal(redacted.includes('4321'), false);
  assert.equal(redacted.includes('superSecretJwtToken'), false);
  assert.equal(redacted.includes('re_live_secret999'), false);
  assert.equal(redacted.includes('verysecretwebhooktoken'), false);
  assert.equal(redacted.includes('alice.secret@example.com'), false);
  assert.ok(redacted.includes('[REDACTED_PATH]\\game.exe'));
  assert.ok(redacted.includes('[REDACTED_WEBHOOK]'));
  assert.ok(redacted.includes('[REDACTED_EMAIL]'));
});
