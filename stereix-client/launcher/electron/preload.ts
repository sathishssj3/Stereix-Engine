import { contextBridge, ipcRenderer } from 'electron';

contextBridge.exposeInMainWorld('ag', {
  library: {
    scan: () => ipcRenderer.invoke('library:scan'),
    scanCached: () => ipcRenderer.invoke('library:scanCached'),
    addCustom: () => ipcRenderer.invoke('library:addCustom'),
    removeGame: (id: string) => ipcRenderer.invoke('library:removeGame', id),
    restoreGame: (id: string) => ipcRenderer.invoke('library:restoreGame', id),
    ignoreGame: (id: string) => ipcRenderer.invoke('library:ignoreGame', id),
    restoreIgnoredGames: () => ipcRenderer.invoke('library:restoreIgnoredGames'),
  },
  vr: {
    status: () => ipcRenderer.invoke('vr:status'),
  },
  config: {
    read:  (id: string) =>
             ipcRenderer.invoke('config:read', id),
    write: (id: string, cfg: unknown) =>
             ipcRenderer.invoke('config:write', id, cfg),
  },
  utils: {
    openConfig: (id: string) => ipcRenderer.invoke('utils:openConfig', id),
    openLog: (id?: string) => ipcRenderer.invoke('utils:openLog', id),
    openLogFolder: () => ipcRenderer.invoke('utils:openLogFolder'),
  },
  inject: {
    deploy: (id: string) =>
              ipcRenderer.invoke('inject:deploy', id),
    cancel: () =>
              ipcRenderer.invoke('inject:cancel'),
    monitor: (pid: number) =>
              ipcRenderer.invoke('inject:monitor', pid),
    uninstall: (id: string) =>
              ipcRenderer.invoke('inject:uninstall', id),
  },
  update: {
    check: () => ipcRenderer.invoke('update:check'),
    getStatus: () => ipcRenderer.invoke('update:getStatus'),
    rollback: () => ipcRenderer.invoke('update:rollback'),
    openFolder: () => ipcRenderer.invoke('update:openFolder'),
  },
  log: {
    onLine: (cb: (line: string) => void) => {
      ipcRenderer.on('log:line', (_, l) => {
        if (typeof l === 'string') cb(l);
      });
    },
    offLine: () =>
      ipcRenderer.removeAllListeners('log:line'),
    export: (lines: unknown) => ipcRenderer.invoke('log:export', lines),
  },
  telemetry: {
    sendReport: (options?: { gameId?: string; userNote?: string }) =>
      ipcRenderer.invoke('telemetry:sendReport', options),
  },
  supervisor: {
    getSafeModeStatus: (gameId: string) =>
      ipcRenderer.invoke('supervisor:getSafeModeStatus', gameId),
    resetStrikes: (target: string) =>
      ipcRenderer.invoke('supervisor:resetStrikes', target),
  },
  diagnostics: {
    probeOpenXr: () => ipcRenderer.invoke('diagnostics:probeOpenXr'),
    exportBundle: (lines?: unknown) =>
      ipcRenderer.invoke('diagnostics:exportBundle', lines),
  },
  doctor: {
    check: () => ipcRenderer.invoke('doctor:check'),
    applyFix: (actionId: string) => ipcRenderer.invoke('doctor:applyFix', actionId),
  },
  window: {
    minimize: () => ipcRenderer.send('window:minimize'),
    maximize: () => ipcRenderer.send('window:maximize'),
    close: () => ipcRenderer.send('window:close'),
    isMaximized: () => ipcRenderer.invoke('window:isMaximized'),
    onMaximizedChange: (callback: (isMaximized: boolean) => void) => {
      const listener = (_event: unknown, val: boolean) => callback(val);
      ipcRenderer.on('window:maximized-change', listener);
      return () => {
        ipcRenderer.removeListener('window:maximized-change', listener);
      };
    },
  },
  shell: {
    openExternal: (url: string) => ipcRenderer.invoke('shell:openExternal', url),
  },
  ai: {
    requestProfile: (req: unknown) => ipcRenderer.invoke('stereix:request-ai-profile', req),
    tuneProfile: (req: unknown) => ipcRenderer.invoke('stereix:tune-ai-profile', req),
    getStatus: () => ipcRenderer.invoke('stereix:get-ai-status'),
  },
  versions: {
    electron: process.versions.electron,
    node: process.versions.node,
    chrome: process.versions.chrome,
  }
});
