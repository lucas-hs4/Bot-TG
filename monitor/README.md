# tg-btc-bot Monitor (Fase 2.5 — PWA Somente Leitura)

Serviço leve em **Python + Flask + SQLite (WAL)** para acompanhar o `tgbot.exe` pelo celular via Tailscale VPN, com histórico rolante de 24h e alerta imediato de `ANOMALY_HALT` / perda de sinal.

## Subir no servidor Ubuntu (Docker)

```bash
cd monitor
cp .env.example .env   
docker compose up -d --build
```

## Comandos essenciais de operação

```bash
docker compose ps            
docker compose logs -f       
docker compose restart       
docker compose down         
```

Acesse no celular (via Tailscale): `http://<IP-TAILSCALE-DO-SERVIDOR>:411/` e use **"Adicionar à tela inicial"** para instalar como PWA.

## Configuração no `config/device.json` (Desktop Windows)

Adicione os campos de telemetria ao seu `config/device.json`:

```json
{
  "adb_path": "C:\\LDPlayer\\LDPlayer9\\adb.exe",
  "device_id": "emulator-5554",
  "expected_width": 1280,
  "expected_height": 720,
  "telemetry_url": "http://<IP-TAILSCALE-DO-SERVIDOR>:411/api/telemetry",
  "telemetry_token": "troque-por-um-token-seguro",
  "telemetry_heartbeat_sec": 5
}
```
