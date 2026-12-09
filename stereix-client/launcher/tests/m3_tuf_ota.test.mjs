import test from 'node:test';
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { createRequire } from 'node:module';

const require = createRequire(import.meta.url);
const {
  OtaTrustStateStore,
  getCanonicalKeysBundleData,
  getCanonicalManifestData,
  installVerifiedOtaBundle,
  readCurrentVersionPointer,
  rollbackToPreviousVersion,
  verifyManifestFreshnessAndTrust,
} = require('../electron-dist/electron/tufOta.js');

function makeTempDir(prefix) {
  return fs.mkdtempSync(path.join(os.tmpdir(), prefix));
}

function genEd25519KeyPair() {
  return crypto.generateKeyPairSync('ed25519', {
    publicKeyEncoding: { type: 'spki', format: 'pem' },
    privateKeyEncoding: { type: 'pkcs8', format: 'pem' },
  });
}

function signKeysBundle(bundle, rootPrivKey) {
  const copy = JSON.parse(JSON.stringify(bundle));
  copy.signature = crypto.sign(null, getCanonicalKeysBundleData(copy), rootPrivKey).toString('hex');
  return copy;
}

function signManifestV2(manifest, targetsPrivKey) {
  const copy = JSON.parse(JSON.stringify(manifest));
  copy.signature = crypto.sign(null, getCanonicalManifestData(copy), targetsPrivKey).toString('hex');
  return copy;
}

function buildPairedBinaries(versionTag) {
  const dllBytes = Buffer.from(`MZ-mock-vrinject-dll-${versionTag}-payload`);
  const dllHashUpper = crypto.createHash('sha256').update(dllBytes).digest('hex').toUpperCase();
  const cliBytes = Buffer.concat([
    Buffer.from(`MZ-mock-vr-inject-cli-${versionTag}-header:`),
    Buffer.from(dllHashUpper, 'utf16le'),
    Buffer.from(':footer'),
  ]);
  const shaderBytes = Buffer.from(`// shader ${versionTag}\n[numthreads(8,8,1)]\nvoid CSMain() {}\n`);
  return {
    'vrinject.dll': dllBytes,
    'vr-inject-cli.exe': cliBytes,
    'shaders/osr_stereo.hlsl': shaderBytes,
  };
}

function makeSignedFixture(opts = {}) {
  const nowMs = opts.nowMs ?? Date.parse('2026-12-08T12:00:00.000Z');
  const rootKP = opts.rootKP ?? genEd25519KeyPair();
  const targetsKP = opts.targetsKP ?? genEd25519KeyPair();
  const version = opts.version ?? '0.2.0';
  const assets = opts.assets ?? buildPairedBinaries(version);
  const files = opts.files ?? Object.keys(assets);

  const hashes = {};
  const fileSizes = {};
  for (const rel of files) {
    const buf = assets[rel] ?? Buffer.from('missing');
    hashes[rel] = crypto.createHash('sha256').update(buf).digest('hex');
    fileSizes[rel] = buf.length;
  }

  const keysBundle = signKeysBundle(
    {
      schemaVersion: 1,
      rootVersion: opts.rootVersion ?? 1,
      issuedAt: opts.keysIssuedAt ?? new Date(nowMs - 60_000).toISOString(),
      expiresAt: opts.keysExpiresAt ?? new Date(nowMs + 86_400_000 * 30).toISOString(),
      keys: [
        {
          keyId: opts.keyId ?? 'targets-2026-rot1',
          role: 'targets',
          algorithm: 'ed25519',
          publicKeyPem: targetsKP.publicKey,
          notBefore: opts.targetNotBefore ?? new Date(nowMs - 60_000).toISOString(),
          expiresAt: opts.targetExpiresAt ?? new Date(nowMs + 86_400_000 * 30).toISOString(),
          revoked: Boolean(opts.revoked),
        },
      ],
    },
    rootKP.privateKey
  );

  const manifest = signManifestV2(
    {
      schemaVersion: 2,
      engineVersion: version,
      keyId: opts.manifestKeyId ?? 'targets-2026-rot1',
      timestamp: opts.timestamp ?? nowMs,
      issuedAt: opts.manifestIssuedAt ?? new Date(nowMs - 10_000).toISOString(),
      expiresAt: opts.manifestExpiresAt ?? new Date(nowMs + 86_400_000 * 7).toISOString(),
      changelog: `Release ${version}`,
      files,
      hashes,
      fileSizes,
    },
    targetsKP.privateKey
  );

  return { nowMs, rootKP, targetsKP, assets, keysBundle, manifest };
}

test('M3.1–M3.3 happy path: install v2 0.2.0 -> upgrade 0.2.1 -> rollback to N-1 0.2.0 preserves anti-rollback floor', async () => {
  const dir = makeTempDir('stereix-m3-happy-');
  try {
    const updatesDir = path.join(dir, 'updates');
    const trustStatePath = path.join(dir, 'ota_trust_state.json');
    const rootKP = genEd25519KeyPair();
    const targetsKP = genEd25519KeyPair();
    const t0 = Date.parse('2026-12-08T12:00:00.000Z');

    // Install 0.2.0
    const v200 = makeSignedFixture({ version: '0.2.0', rootKP, targetsKP, nowMs: t0 });
    const res1 = await installVerifiedOtaBundle({
      updatesDir,
      trustStatePath,
      manifest: v200.manifest,
      keysBundle: v200.keysBundle,
      pinnedRootPublicKeyPem: rootKP.publicKey,
      currentAppVersion: '0.1.169',
      requireV2: true,
      nowMs: t0,
      fetchFileBytes: async (f) => v200.assets[f],
    });
    assert.equal(res1.ok, true);
    assert.equal(res1.installedVersion, '0.2.0');
    assert.equal(res1.previousVersion, null);

    // Upgrade to 0.2.1 (retaining 0.2.0 as N-1)
    const v201 = makeSignedFixture({ version: '0.2.1', rootKP, targetsKP, nowMs: t0 + 60_000 });
    const res2 = await installVerifiedOtaBundle({
      updatesDir,
      trustStatePath,
      manifest: v201.manifest,
      keysBundle: v201.keysBundle,
      pinnedRootPublicKeyPem: rootKP.publicKey,
      currentAppVersion: '0.1.169',
      requireV2: true,
      nowMs: t0 + 60_000,
      fetchFileBytes: async (f) => v201.assets[f],
    });
    assert.equal(res2.ok, true);
    assert.equal(res2.installedVersion, '0.2.1');
    assert.equal(res2.previousVersion, '0.2.0');
    assert.deepEqual(fs.readFileSync(path.join(updatesDir, 'vrinject.dll')), v201.assets['vrinject.dll']);
    assert.equal(
      fs.readdirSync(updatesDir).some((n) => n.startsWith('.staging_')),
      false
    );

    // 1-click N-1 rollback back to 0.2.0
    const rb = rollbackToPreviousVersion({
      updatesDir,
      trustStatePath,
      pinnedRootPublicKeyPem: rootKP.publicKey,
      currentAppVersion: '0.1.169',
      nowMs: t0 + 120_000,
    });
    assert.equal(rb.ok, true);
    assert.equal(rb.restoredVersion, '0.2.0');
    assert.deepEqual(fs.readFileSync(path.join(updatesDir, 'vrinject.dll')), v200.assets['vrinject.dll']);
    const ptrAfterRb = readCurrentVersionPointer(updatesDir);
    assert.equal(ptrAfterRb?.activeVersion, '0.2.0');
    assert.equal(ptrAfterRb?.previousVersion, null);

    // Anti-rollback floor remains 0.2.1 so MITM replay of remote 0.2.0 OTA manifest is STILL blocked
    const persisted = new OtaTrustStateStore(trustStatePath).load('0.1.169');
    assert.equal(persisted.highestTrustedVersion, '0.2.1');
    const replayCheck = verifyManifestFreshnessAndTrust(v200.manifest, {
      pinnedRootPublicKeyPem: rootKP.publicKey,
      keysBundle: v200.keysBundle,
      persistedState: persisted,
      currentAppVersion: '0.1.169',
      nowMs: t0 + 120_000,
      requireV2: true,
    });
    assert.equal(replayCheck.ok, false);
    assert.equal(replayCheck.code, 'VERSION_ROLLBACK');
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('M3.4 negative tests: rejects bad root sig, expired keys, root rollback, unknown/revoked/expired target keys, bad manifest sig, expired manifest, and downgrades', () => {
  const dir = makeTempDir('stereix-m3-neg-');
  try {
    const f = makeSignedFixture({ version: '0.2.0' });
    const rogueKP = genEd25519KeyPair();

    // 1. Bad Root signature on keys.json
    const badRootKeys = signKeysBundle(f.keysBundle, rogueKP.privateKey);
    const rBadRoot = verifyManifestFreshnessAndTrust(f.manifest, {
      pinnedRootPublicKeyPem: f.rootKP.publicKey,
      keysBundle: badRootKeys,
      currentAppVersion: '0.1.169',
      nowMs: f.nowMs,
      requireV2: true,
    });
    assert.equal(rBadRoot.ok, false);
    assert.equal(rBadRoot.code, 'BAD_ROOT_SIGNATURE');

    // 2. Expired keys.json
    const expKeys = makeSignedFixture({
      rootKP: f.rootKP,
      targetsKP: f.targetsKP,
      keysIssuedAt: '2026-01-01T00:00:00.000Z',
      keysExpiresAt: '2026-02-01T00:00:00.000Z',
      nowMs: f.nowMs,
    });
    const rKeysExp = verifyManifestFreshnessAndTrust(expKeys.manifest, {
      pinnedRootPublicKeyPem: f.rootKP.publicKey,
      keysBundle: expKeys.keysBundle,
      currentAppVersion: '0.1.169',
      nowMs: f.nowMs,
      requireV2: true,
    });
    assert.equal(rKeysExp.ok, false);
    assert.equal(rKeysExp.code, 'KEYS_EXPIRED');

    // 3. rootVersion rollback
    const oldRootVer = makeSignedFixture({ rootKP: f.rootKP, targetsKP: f.targetsKP, rootVersion: 1, nowMs: f.nowMs });
    const rRootRb = verifyManifestFreshnessAndTrust(oldRootVer.manifest, {
      pinnedRootPublicKeyPem: f.rootKP.publicKey,
      keysBundle: oldRootVer.keysBundle,
      persistedState: {
        schemaVersion: 1,
        highestTrustedVersion: '0.2.0',
        lastVerifiedTimestamp: f.nowMs - 1000,
        highestRootVersion: 2,
        activeVersion: '0.2.0',
        previousVersion: null,
        updatedAtUtc: '',
      },
      currentAppVersion: '0.1.169',
      nowMs: f.nowMs,
      requireV2: true,
    });
    assert.equal(rRootRb.ok, false);
    assert.equal(rRootRb.code, 'ROOT_ROLLBACK');

    // 4. Unknown keyId
    const unkManifest = signManifestV2({ ...f.manifest, keyId: 'unknown-attacker-key' }, f.targetsKP.privateKey);
    const rUnk = verifyManifestFreshnessAndTrust(unkManifest, {
      pinnedRootPublicKeyPem: f.rootKP.publicKey,
      keysBundle: f.keysBundle,
      currentAppVersion: '0.1.169',
      nowMs: f.nowMs,
      requireV2: true,
    });
    assert.equal(rUnk.ok, false);
    assert.equal(rUnk.code, 'UNKNOWN_KEY_ID');

    // 5. Revoked delegated key
    const revFix = makeSignedFixture({ rootKP: f.rootKP, targetsKP: f.targetsKP, revoked: true, nowMs: f.nowMs });
    const rRev = verifyManifestFreshnessAndTrust(revFix.manifest, {
      pinnedRootPublicKeyPem: f.rootKP.publicKey,
      keysBundle: revFix.keysBundle,
      currentAppVersion: '0.1.169',
      nowMs: f.nowMs,
      requireV2: true,
    });
    assert.equal(rRev.ok, false);
    assert.equal(rRev.code, 'KEY_REVOKED');

    // 6. Expired delegated key
    const expKeyFix = makeSignedFixture({
      rootKP: f.rootKP,
      targetsKP: f.targetsKP,
      targetNotBefore: '2026-01-01T00:00:00.000Z',
      targetExpiresAt: '2026-02-01T00:00:00.000Z',
      nowMs: f.nowMs,
    });
    const rKeyExp = verifyManifestFreshnessAndTrust(expKeyFix.manifest, {
      pinnedRootPublicKeyPem: f.rootKP.publicKey,
      keysBundle: expKeyFix.keysBundle,
      currentAppVersion: '0.1.169',
      nowMs: f.nowMs,
      requireV2: true,
    });
    assert.equal(rKeyExp.ok, false);
    assert.equal(rKeyExp.code, 'KEY_EXPIRED');

    // 7. Tampered manifest fileSizes or hashes -> BAD_MANIFEST_SIGNATURE
    const tamperedSizes = JSON.parse(JSON.stringify(f.manifest));
    tamperedSizes.fileSizes['vrinject.dll'] = 999999;
    const rBadManSig = verifyManifestFreshnessAndTrust(tamperedSizes, {
      pinnedRootPublicKeyPem: f.rootKP.publicKey,
      keysBundle: f.keysBundle,
      currentAppVersion: '0.1.169',
      nowMs: f.nowMs,
      requireV2: true,
    });
    assert.equal(rBadManSig.ok, false);
    assert.equal(rBadManSig.code, 'BAD_MANIFEST_SIGNATURE');

    // 8. Expired manifest -> MANIFEST_EXPIRED (anti-freeze attack)
    const expManifestFix = makeSignedFixture({
      rootKP: f.rootKP,
      targetsKP: f.targetsKP,
      manifestIssuedAt: '2026-01-01T00:00:00.000Z',
      manifestExpiresAt: '2026-02-01T00:00:00.000Z',
      nowMs: f.nowMs,
    });
    const rManExp = verifyManifestFreshnessAndTrust(expManifestFix.manifest, {
      pinnedRootPublicKeyPem: f.rootKP.publicKey,
      keysBundle: expManifestFix.keysBundle,
      currentAppVersion: '0.1.169',
      nowMs: f.nowMs,
      requireV2: true,
    });
    assert.equal(rManExp.ok, false);
    assert.equal(rManExp.code, 'MANIFEST_EXPIRED');

    // 9. Version rollback & timestamp rollback with persisted state
    const store = new OtaTrustStateStore(path.join(dir, 'trust.json'));
    const v205 = makeSignedFixture({ version: '0.2.5', rootKP: f.rootKP, targetsKP: f.targetsKP, nowMs: f.nowMs });
    const persisted = store.recordTrustedPromotion(v205.manifest, { defaultAppVersion: '0.1.169' });

    const rVerRb = verifyManifestFreshnessAndTrust(f.manifest, {
      pinnedRootPublicKeyPem: f.rootKP.publicKey,
      keysBundle: f.keysBundle,
      persistedState: persisted,
      currentAppVersion: '0.1.169',
      nowMs: f.nowMs,
      requireV2: true,
    });
    assert.equal(rVerRb.ok, false);
    assert.equal(rVerRb.code, 'VERSION_ROLLBACK');

    const olderTsSameVer = makeSignedFixture({
      version: '0.2.5',
      rootKP: f.rootKP,
      targetsKP: f.targetsKP,
      timestamp: f.nowMs - 5000,
      nowMs: f.nowMs,
    });
    const rTsRb = verifyManifestFreshnessAndTrust(olderTsSameVer.manifest, {
      pinnedRootPublicKeyPem: f.rootKP.publicKey,
      keysBundle: olderTsSameVer.keysBundle,
      persistedState: persisted,
      currentAppVersion: '0.1.169',
      nowMs: f.nowMs,
      requireV2: true,
    });
    assert.equal(rTsRb.ok, false);
    assert.equal(rTsRb.code, 'TIMESTAMP_ROLLBACK');
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('M3.4 negative tests: rejects truncated assets, mismatched vrinject/cli pairs, and tampered N-1 backup without mutating active install', async () => {
  const dir = makeTempDir('stereix-m3-assets-');
  try {
    const updatesDir = path.join(dir, 'updates');
    const trustStatePath = path.join(dir, 'ota_trust_state.json');
    const rootKP = genEd25519KeyPair();
    const targetsKP = genEd25519KeyPair();
    const t0 = Date.parse('2026-12-08T12:00:00.000Z');

    // Seed valid 0.2.0 installation first
    const baseFix = makeSignedFixture({ version: '0.2.0', rootKP, targetsKP, nowMs: t0 });
    const initRes = await installVerifiedOtaBundle({
      updatesDir,
      trustStatePath,
      manifest: baseFix.manifest,
      keysBundle: baseFix.keysBundle,
      pinnedRootPublicKeyPem: rootKP.publicKey,
      currentAppVersion: '0.1.169',
      requireV2: true,
      nowMs: t0,
      fetchFileBytes: async (f) => baseFix.assets[f],
    });
    assert.equal(initRes.ok, true);

    // 1. Truncated asset fails closed with ASSET_SIZE_MISMATCH and preserves 0.2.0
    const nextFix = makeSignedFixture({ version: '0.2.1', rootKP, targetsKP, nowMs: t0 + 10_000 });
    const truncRes = await installVerifiedOtaBundle({
      updatesDir,
      trustStatePath,
      manifest: nextFix.manifest,
      keysBundle: nextFix.keysBundle,
      pinnedRootPublicKeyPem: rootKP.publicKey,
      currentAppVersion: '0.1.169',
      requireV2: true,
      nowMs: t0 + 10_000,
      fetchFileBytes: async (f) =>
        f === 'vrinject.dll' ? nextFix.assets[f].subarray(0, 8) : nextFix.assets[f],
    });
    assert.equal(truncRes.ok, false);
    assert.equal(truncRes.code, 'ASSET_SIZE_MISMATCH');
    assert.deepEqual(fs.readFileSync(path.join(updatesDir, 'vrinject.dll')), baseFix.assets['vrinject.dll']);
    assert.equal(fs.readdirSync(updatesDir).some((n) => n.startsWith('.staging_')), false);

    // 2. Mismatched pair: vr-inject-cli.exe does NOT embed EXPECTED_DLL_HASH of vrinject.dll
    const badPairAssets = {
      'vrinject.dll': Buffer.from('MZ-unpaired-dll-bytes'),
      'vr-inject-cli.exe': Buffer.from('MZ-cli-missing-utf16le-hash'),
      'shaders/osr_stereo.hlsl': Buffer.from('void CSMain() {}'),
    };
    const badPairFix = makeSignedFixture({
      version: '0.2.2',
      assets: badPairAssets,
      rootKP,
      targetsKP,
      nowMs: t0 + 20_000,
    });
    const pairRes = await installVerifiedOtaBundle({
      updatesDir,
      trustStatePath,
      manifest: badPairFix.manifest,
      keysBundle: badPairFix.keysBundle,
      pinnedRootPublicKeyPem: rootKP.publicKey,
      currentAppVersion: '0.1.169',
      requireV2: true,
      nowMs: t0 + 20_000,
      fetchFileBytes: async (f) => badPairFix.assets[f],
    });
    assert.equal(pairRes.ok, false);
    assert.equal(pairRes.code, 'PAIRED_BINARY_MISMATCH');
    assert.deepEqual(fs.readFileSync(path.join(updatesDir, 'vrinject.dll')), baseFix.assets['vrinject.dll']);

    // 3. Upgrade cleanly to 0.2.3, tamper N-1 snapshot on disk, and verify rollback rejects with ROLLBACK_TAMPERED
    const goodNextFix = makeSignedFixture({ version: '0.2.3', rootKP, targetsKP, nowMs: t0 + 30_000 });
    const upgRes = await installVerifiedOtaBundle({
      updatesDir,
      trustStatePath,
      manifest: goodNextFix.manifest,
      keysBundle: goodNextFix.keysBundle,
      pinnedRootPublicKeyPem: rootKP.publicKey,
      currentAppVersion: '0.1.169',
      requireV2: true,
      nowMs: t0 + 30_000,
      fetchFileBytes: async (f) => goodNextFix.assets[f],
    });
    assert.equal(upgRes.ok, true);

    fs.writeFileSync(path.join(updatesDir, 'versions', '0.2.0', 'vrinject.dll'), Buffer.from('TAMPERED'));
    const rbTampered = rollbackToPreviousVersion({
      updatesDir,
      trustStatePath,
      pinnedRootPublicKeyPem: rootKP.publicKey,
      currentAppVersion: '0.1.169',
      nowMs: t0 + 40_000,
    });
    assert.equal(rbTampered.ok, false);
    assert.equal(rbTampered.code, 'ROLLBACK_TAMPERED');
    assert.deepEqual(fs.readFileSync(path.join(updatesDir, 'vrinject.dll')), goodNextFix.assets['vrinject.dll']);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
