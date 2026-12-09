### Bot TG

Baseado na arquitetura do motor em C++20, visão computacional e dashboard Docker/PWA[cite: 6]:

```markdown
# Bot TG — Motor de Automação em C++20 com Visão Computacional e Telemetria Remota

Sistema modular de automação determinística em **C++20** para execução de rotinas complexas via **ADB (Android Debug Bridge)** em segundo plano (sem sequestrar mouse ou teclado), combinado a uma interface desktop nativa em Win32 e um painel web PWA em container Docker para monitoramento remoto via VPN.

> 📸 *(Adicione aqui 1 print da interface desktop `tgbot_gui.exe` e 1 print do painel PWA no celular)*

## Destaques Técnicos e Arquitetura

- **Captura 100% em RAM (Zero Disk I/O):** Executa `adb exec-out screencap -p` via pipes nativos da API Win32 (`CreateProcessW` / `CreatePipe` com wrapper RAII) e decodifica o PNG diretamente em `cv::Mat`, sem gravar arquivos temporários em disco durante o loop.
- **Visão Computacional & OCR Local (CPU-Only):**
  - Cache em RAM de mais de 300 templates PNG com suporte a máscara alpha (BGRA), correspondência por bordas (`cv::Canny`), detecção geométrica/HSV e medição de luminância/saturação.
  - Integração com **Tesseract OCR** (`IOcrEngine` / `TesseractOcrEngine`) com pré-processamento (escala, binarização Otsu e inversão) em ROIs restritas.
- **Máquina de Estados Finita (FSM) Orientada a Dados:**
  - Rotinas declarativas em JSON (`dailies.json`, `dailies_combat.json` e `full_run.json` unificado via `tools/build_full_run.py`).
  - Otimização de detecção *Fast Path* via grafo de transições esperadas (`expected_next`), verificação pós-clique (`verify_effect`), Relógio Lógico (horários/dias da semana) e modo `--inspect` 100% offline para diagnóstico visual.
  - **Segurança e Tolerância a Falhas:** Protocolo `ANOMALY_HALT` com caixa-preta em RAM (*Ring Buffer* dos últimos 10 frames) e *Guardrail Financeiro* pré-toque para bloquear gastos acidentais.
- **Telemetria Assíncrona e Monitoramento Mobile (PWA):**
  - Cliente HTTP nativo em C++ (`WinHTTP` + `std::jthread`) com fila em RAM que prioriza eventos críticos.
  - Microsserviço em `monitor/` (**Flask + Gunicorn + SQLite em modo WAL**) empacotado com **Docker Compose** no Ubuntu Server e acessível pelo celular via Tailscale VPN.

## Stack Tecnológica

- **Core & GUI:** C++20, CMake, vcpkg, OpenCV 4, Tesseract OCR, `nlohmann-json`, Win32 API, WinHTTP
- **Monitoramento Remoto (`monitor/`):** Python, Flask, Gunicorn, SQLite (WAL), HTML5/CSS3/JS (PWA), Docker & Docker Compose
- **Automação & Rede:** ADB, Tailscale VPN, Ubuntu Server

## Estrutura do Projeto

- `src/core/` — Controle ADB em RAM, CLI (`--routine`, `--inspect`, `--screenshot`, `--debug`), logger *thread-safe*, randomizador e telemetria (`StatusTracker`).
- `src/vision/` — Detecção de templates/HSV/Canny (`ScreenDetector`) e motor de OCR (`TesseractOcrEngine`).
- `src/fsm/` — Parser de rotinas JSON (`RoutineDef`), máquina de estados (`StateMachine`) e interface de combate (`ICombatHandler`).
- `src/gui/` — Interface gráfica nativa Win32 (`tgbot_gui.exe`) com fila de execução e visualização de logs em tempo real.
- `monitor/` — Painel web PWA somente leitura com histórico rolante de 24h e alertas de `ANOMALY_HALT`.
- `tools/` — Script `build_full_run.py` para unificação e validação de rotinas.

## Como Compilar e Executar

### 1. Motor C++ (Windows / MSVC + vcpkg)
```bash
cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE=<caminho-do-vcpkg>/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release