module.exports = {
  appId:       'dev.stereix.engine',
  productName: 'Stereix Engine',
  copyright:   'Copyright © 2026 Mesmeran Lab',
  asar:        true,

  // HIGH-01: Harden packaged Electron binary via @electron/fuses (applied right before Authenticode signing)
  // Note: STEREIX_DEV_UNHARDENED=1 is strictly for local dev sync:installed workflows only.
  electronFuses: {
    runAsNode: false,
    enableCookieEncryption: true,
    enableNodeOptionsEnvironmentVariable: false,
    enableNodeCliInspectArguments: false,
    enableEmbeddedAsarIntegrityValidation: process.env.STEREIX_DEV_UNHARDENED !== '1',
    onlyLoadAppFromAsar: true,
    grantFileProtocolExtraPrivileges: false,
  },

  directories: {
    output: 'dist-electron',
    buildResources: 'assets'
  },

  files: [
    'frontend-dist/**/*',
    'electron-dist/**/*',
    'assets/icon.ico',
    'assets/taskbar_icon.ico',
    'package.json'
  ],

  win: {
    icon: 'assets/icon.ico',
    signtoolOptions: {
      publisherName: 'Mesmeran Lab'
    },
    target: [
      { target: 'nsis', arch: ['x64'] },
      { target: 'portable', arch: ['x64'] }
    ],
    cscLink: process.env.SIGN_CERT_PATH || undefined,
    cscKeyPassword: process.env.SIGN_CERT_PASS || undefined,
  },

  nsis: {
    oneClick:                           true,
    perMachine:                         false,
    allowToChangeInstallationDirectory: false,
    installerIcon:   'assets/icon.ico',
    uninstallerIcon: 'assets/icon.ico',
    installerHeaderIcon: 'assets/icon.ico',
    createDesktopShortcut: true,
    createStartMenuShortcut: true,
    shortcutName: 'Stereix Engine',
    artifactName: 'Stereix-Engine-Setup-${version}.${ext}',
  },

  portable: {
    artifactName: 'Stereix-Engine-Portable-${version}.${ext}',
  },

  extraResources: [
    {
      from: '../build/bin/vrinject.dll',
      to:   'vrinject.dll'
    },
    {
      from: '../build/bin/vr-inject-cli.exe',
      to:   'vr-inject-cli.exe'
    },
    {
      from: '../build/bin/onnxruntime.dll',
      to:   'onnxruntime.dll'
    },
    {
      from: '../build/bin/DirectML.dll',
      to:   'DirectML.dll'
    },
    {
      from: '../build/bin/proxy/d3d11.dll',
      to:   'proxy/d3d11.dll'
    },
    {
      from: '../build/bin/proxy/dxgi.dll',
      to:   'proxy/dxgi.dll'
    },
    {
      from: '../build/bin/shaders',
      to:   'shaders'
    },
    {
      from: '../models',
      to:   'models'
    },
    {
      from: '../profiles',
      to:   'profiles'
    },
    {
      from: '../build/bin/adapters',
      to:   'adapters'
    },
  ],

  publish: {
    provider: 'github',
    owner: 'sathishssj3',
    repo: 'Stereix-Engine',
    releaseType: 'release',
  },
};
