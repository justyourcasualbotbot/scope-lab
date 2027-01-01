import { once } from "node:events";
import { readFileSync } from "node:fs";
import net from "node:net";
import tls from "node:tls";
import type { Certificate } from "./tls";

export interface Proxy {
  readonly port: number;
  close(): Promise<void>;
}

/** Passes bytes on to `port` of this machine, over whatever `server` accepts. */
async function listen(
  server: net.Server,
  event: "connection" | "secureConnection",
  join: (client: net.Socket, daemon: net.Socket) => void,
  port: number,
): Promise<Proxy> {
  const open = new Set<net.Socket>();
  server.on(event, (client: net.Socket) => {
    const daemon = net.connect(port, "127.0.0.1");
    for (const socket of [client, daemon]) {
      open.add(socket);
      // A browser closes connections as it likes; either end takes the other with it.
      socket.on("error", () => socket.destroy());
      socket.on("close", () => {
        open.delete(socket);
        client.destroy();
        daemon.destroy();
      });
    }
    join(client, daemon);
  });
  server.listen(0, "127.0.0.1");
  await once(server, "listening");
  return {
    port: (server.address() as net.AddressInfo).port,
    async close() {
      for (const socket of open) socket.destroy();
      server.close();
      await once(server, "close");
    },
  };
}

/** What a reverse proxy does in front of `scoped`: it ends TLS and passes plain bytes on. */
export function tlsProxy(port: number, { cert, key }: Certificate): Promise<Proxy> {
  const server = tls.createServer({ cert: readFileSync(cert), key: readFileSync(key) });
  return listen(
    server,
    "secureConnection",
    (client, daemon) => {
      client.pipe(daemon).pipe(client);
    },
    port,
  );
}

export interface Wire {
  /** One way. */
  readonly delayMs: number;
  readonly bytesPerSecond: number;
}

/** A slow connection: every byte arrives late, and no faster than the wire carries it. */
export function slowProxy(port: number, wire: Wire): Promise<Proxy> {
  function carry(from: net.Socket, to: net.Socket): void {
    let free = 0;
    let queued = 0;
    from.on("data", (chunk: Buffer) => {
      const now = Date.now();
      free = Math.max(free, now) + (chunk.length / wire.bytesPerSecond) * 1000;
      queued += chunk.length;
      // A full wire holds the sender back, as a real one does.
      if (queued > 32_768) from.pause();
      setTimeout(
        () => {
          queued -= chunk.length;
          if (!to.destroyed) to.write(chunk);
          if (queued <= 32_768) from.resume();
        },
        free - now + wire.delayMs,
      );
    });
  }
  return listen(
    net.createServer(),
    "connection",
    (client, daemon) => {
      carry(client, daemon);
      carry(daemon, client);
    },
    port,
  );
}
