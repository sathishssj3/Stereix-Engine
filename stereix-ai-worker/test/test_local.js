/**
 * Local Test Suite for Stereix Cloud AI Profile Generator
 */

import worker from '../src/index.ts';

async function runTests() {
  console.log('====================================================');
  console.log('  Testing Stereix Cloud AI (Qwen 2.5 1.5B Engine)   ');
  console.log('====================================================\n');

  // Test 1: Health check
  console.log('[Test 1] Health Check...');
  const healthReq = new Request('https://ai.stereix.io/api/v1/health', { method: 'GET' });
  const healthRes = await worker.fetch(healthReq, { AI: null });
  const healthData = await healthRes.json();
  console.log('  Response:', healthData);
  if (healthData.status === 'online') {
    console.log('  -> PASS: Health check online.\n');
  } else {
    throw new Error('Health check failed');
  }

  // Test 2: Generate Profile for Sekiro: Shadows Die Twice
  console.log('[Test 2] Generating Profile for "Sekiro: Shadows Die Twice"...');
  const sekiroReq = new Request('https://ai.stereix.io/api/v1/generate-profile', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({
      gameName: 'Sekiro: Shadows Die Twice',
      exeName: 'sekiro.exe',
      steamAppId: '814380',
      detectedEngine: 'Generic',
      detectedApi: 'DX11',
      additionalHints: 'FromSoftware engine, 3rd-person katana action, lock-on camera',
    }),
  });
  const sekiroRes = await worker.fetch(sekiroReq, { AI: null });
  const sekiroData = await sekiroRes.json();
  console.log('  Generated Profile for Sekiro:');
  console.log(' ', JSON.stringify(sekiroData.profile, null, 2));

  if (sekiroData.profile.id === '814380' && sekiroData.profile.convergence >= 3.0) {
    console.log('  -> PASS: Sekiro profile generated with proper 3rd-person convergence!\n');
  } else {
    throw new Error('Sekiro profile validation failed');
  }

  // Test 3: Generate Profile for Unreal Engine 5 Game (Lords of the Fallen)
  console.log('[Test 3] Generating Profile for UE5 Game (Lords of the Fallen)...');
  const ue5Req = new Request('https://ai.stereix.io/api/v1/generate-profile', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({
      gameName: 'Lords of the Fallen',
      exeName: 'LOTF2-Win64-Shipping.exe',
      steamAppId: '1501750',
      detectedEngine: 'UnrealEngine5',
      detectedApi: 'DX12',
    }),
  });
  const ue5Res = await worker.fetch(ue5Req, { AI: null });
  const ue5Data = await ue5Res.json();
  console.log('  Generated Profile for UE5 Game:');
  console.log('  Engine:', ue5Data.profile.engine, '| Precision:', ue5Data.profile.matrixPrecision, '| ReverseZ:', ue5Data.profile.reverseZ);

  if (ue5Data.profile.matrixPrecision === 'Double64' && ue5Data.profile.reverseZ === true) {
    console.log('  -> PASS: UE5 profile correctly flagged Double64 LWC precision and Reverse-Z!\n');
  } else {
    throw new Error('UE5 profile validation failed');
  }

  // Test 4: Interactive Tuning (User says 3D is too intense)
  console.log('[Test 4] Interactive Profile Tuning (Voice/User Feedback)...');
  const tuneReq = new Request('https://ai.stereix.io/api/v1/tune-profile', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({
      currentProfile: sekiroData.profile,
      userFeedback: 'Stereix, 3D effect gives me eye strain, make it more comfortable',
    }),
  });
  const tuneRes = await worker.fetch(tuneReq, { AI: null });
  const tuneData = await tuneRes.json();
  console.log('  Adjusted Convergence:', tuneData.profile.convergence, '(Initial was', sekiroData.profile.convergence, ')');

  if (tuneData.profile.convergence > sekiroData.profile.convergence) {
    console.log('  -> PASS: Convergence distance successfully increased to relieve eye strain!\n');
  } else {
    throw new Error('Profile tuning validation failed');
  }

  console.log('====================================================');
  console.log('  ALL CLOUD AI TESTS PASSED SUCCESSFULLY!          ');
  console.log('====================================================');
}

runTests().catch((err) => {
  console.error('Test suite failed:', err);
  process.exit(1);
});
