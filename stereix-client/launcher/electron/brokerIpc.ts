import * as net from 'net';
import * as crypto from 'crypto';

export interface BrokerIpcResult {
  ok: boolean;
  exitCode: number;
  resolvedPid?: number;
}

export interface BrokerIpcServerHandle {
  pipeName: string;
  waitForResult: () => Promise<BrokerIpcResult | null>;
  close: () => void;
}

interface HelloMessage {
  type?: string;
  clientChallenge?: string;
  cliPid?: number;
}

export function isValidClientChallenge(challenge: unknown): challenge is string {
  return typeof challenge === 'string' && /^[0-9a-f]{64}$/i.test(challenge);
}

export async function createBrokerIpcServer(
  jobPayload: Record<string, unknown>,
  timeoutMs = 180000
): Promise<BrokerIpcServerHandle> {
  const pipeSuffix = crypto.randomBytes(16).toString('hex');
  const pipeName = `\\\\.\\pipe\\stereix_broker_${pipeSuffix}`;
  const nonce = crypto.randomBytes(32).toString('hex');
  const payloadStr = JSON.stringify(jobPayload);
  const payloadHash = crypto.createHash('sha256').update(payloadStr, 'utf-8').digest('hex');

  let closed = false;
  let capturedResult: BrokerIpcResult | null = null;
  let resolveResult: ((res: BrokerIpcResult | null) => void) | null = null;

  const resultPromise = new Promise<BrokerIpcResult | null>((resolve) => {
    resolveResult = resolve;
  });

  const settleResult = (res: BrokerIpcResult | null) => {
    if (resolveResult) {
      const fn = resolveResult;
      resolveResult = null;
      fn(res);
    }
  };

  let activeSocket: net.Socket | null = null;

  const server = net.createServer((socket) => {
    if (closed) {
      socket.destroy();
      return;
    }
    activeSocket = socket;
    let buffer = '';
    let sentJob = false;

    socket.setEncoding('utf8');
    socket.on('data', (chunk: string) => {
      buffer += chunk;
      let newlineIdx = buffer.indexOf('\n');
      while (newlineIdx !== -1) {
        const line = buffer.slice(0, newlineIdx).trim();
        buffer = buffer.slice(newlineIdx + 1);
        if (line.length > 0) {
          try {
            const msg = JSON.parse(line) as HelloMessage & Partial<BrokerIpcResult>;
            if (!sentJob && msg.type === 'hello' && isValidClientChallenge(msg.clientChallenge)) {
              sentJob = true;
              const hmac = crypto
                .createHmac('sha256', Buffer.from(nonce, 'utf-8'))
                .update(`${msg.clientChallenge}:${payloadHash}`, 'utf-8')
                .digest('hex');
              const envelope = JSON.stringify({
                nonce,
                payload: payloadStr,
                payloadHash,
                hmac,
              });
              socket.write(`${envelope}\n`, 'utf8');
            } else if (msg.type === 'result') {
              capturedResult = {
                ok: Boolean(msg.ok),
                exitCode: typeof msg.exitCode === 'number' ? msg.exitCode : 1,
                resolvedPid: typeof msg.resolvedPid === 'number' ? msg.resolvedPid : undefined,
              };
              settleResult(capturedResult);
            }
          } catch {
            socket.destroy();
            return;
          }
        }
        newlineIdx = buffer.indexOf('\n');
      }
    });

    socket.on('error', () => {
      settleResult(capturedResult);
    });

    socket.on('close', () => {
      settleResult(capturedResult);
    });
  });

  const close = () => {
    if (closed) return;
    closed = true;
    clearTimeout(timer);
    try {
      activeSocket?.destroy();
    } catch {}
    try {
      server.close();
    } catch {}
    settleResult(capturedResult);
  };

  const timer = setTimeout(() => {
    close();
  }, Math.max(1000, timeoutMs));

  await new Promise<void>((resolve, reject) => {
    const onErr = (err: Error) => {
      server.removeListener('listening', onListen);
      clearTimeout(timer);
      reject(err);
    };
    const onListen = () => {
      server.removeListener('error', onErr);
      resolve();
    };
    server.once('error', onErr);
    server.once('listening', onListen);
    server.listen(pipeName);
  });

  return {
    pipeName,
    waitForResult: () => resultPromise,
    close,
  };
}
