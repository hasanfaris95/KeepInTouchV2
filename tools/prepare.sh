#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

mkdir -p include certs

if [[ ! -f include/local_config.h ]]; then
  cp include/local_config.example.h include/local_config.h
  echo "Created include/local_config.h — edit AP_PASSWORD before deploying."
fi

if [[ ! -f certs/local-server.key || ! -f certs/local-server.crt ]]; then
  command -v openssl >/dev/null || { echo "OpenSSL is required to generate the local HTTPS certificate." >&2; exit 1; }
  openssl req -x509 -newkey rsa:2048 -sha256 -nodes \
    -keyout certs/local-server.key \
    -out certs/local-server.crt \
    -days 3650 \
    -subj "/CN=192.168.4.1" \
    -addext "subjectAltName=IP:192.168.4.1,DNS:keepintouch.local"
fi

python3 - <<'PY'
from pathlib import Path
import json
cert = Path("certs/local-server.crt").read_text()
key = Path("certs/local-server.key").read_text()
header = (
    "#pragma once\n"
    "static const char SERVER_CERT_PEM[] = " + json.dumps(cert) + ";\n"
    "static const char SERVER_KEY_PEM[] = " + json.dumps(key) + ";\n"
)
Path("include/server_credentials.h").write_text(header)
print("Generated include/server_credentials.h")
PY

echo "Setup complete. Build KIT-001 with: pio run -e kit001"
