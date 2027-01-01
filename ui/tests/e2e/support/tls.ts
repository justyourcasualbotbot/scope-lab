import { execFileSync } from "node:child_process";
import path from "node:path";

export interface Certificate {
  readonly cert: string;
  readonly key: string;
}

/** A self-signed certificate for 127.0.0.1, made in `dir`. */
export function makeCertificate(dir: string): Certificate {
  const certificate = { cert: path.join(dir, "cert.pem"), key: path.join(dir, "key.pem") };
  execFileSync(
    "openssl",
    [
      ...["req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes"],
      ...["-keyout", certificate.key, "-out", certificate.cert, "-days", "2"],
      ...["-subj", "/CN=scope-test", "-addext", "subjectAltName=IP:127.0.0.1"],
    ],
    { stdio: "ignore" },
  );
  return certificate;
}
