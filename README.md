# rdws_us

Projeto C++ modular para um sistema de análise de sensores IoT agrícolas (fazendas → campos → devices → sensores → leituras). Arquitetura de microserviços: cada recurso é um serviço independente que se conecta a um **service broker** central via socket (TCP/UNIX) e é roteado por HTTP através de um **gateway**.

## Visão geral da arquitetura

```
Cliente HTTP
    │
    ▼
HttpGateway (cpp-httplib) ── AuthMiddleware (API key / JWT HS256)
    │
    ▼
ServiceGateway (broker) ── EventRouter (resolve capability por método+path) ── EventBus (pub/sub interno)
    │  (socket TCP/UNIX, framing de mensagens)
    ▼
Microserviços (registram capabilities, processam requests, respondem)
```

- O gateway converte cada requisição HTTP num payload no contrato `LambdaEvent`/`LambdaContext` e a roteia para o microserviço capaz de atender a `capability` solicitada.
- Suporta modo síncrono (aguarda resposta com timeout configurável por capability) e assíncrono (retorna `202` + `requestId`, consultável depois via `GET /requests/{id}`).
- Observabilidade: métricas por capability (latência avg/p99, taxa de erro), `GET /health`, `GET /status`, `GET /connections`, logs estruturados (spdlog).

## Microserviços (`src/services/`)

| Serviço | Capabilities | Descrição |
|---|---|---|
| `auth_service` | `auth.login` | Autenticação; emite JWT Bearer (HS256). Endpoint público, sem auth prévia. Depois de 5 senhas erradas seguidas, o usuário é recusado por 1 minuto (`429`). |
| `farm_service` | `farm.list/get/create/update/delete`, `farm_member.list/set/delete` | CRUD de fazendas e dos membros de cada uma. `farm.access` e `farm.memberships` (internas): o papel de um usuário numa fazenda, para as checagens dos outros serviços. |
| `field_service` | `field.list/get/create/update/delete` | CRUD de campos (associados a uma fazenda). |
| `device_service` | `device.list/get/create/update/delete` + `device_credential.get_active/rotate/revoke/list_active` (internas) | CRUD de devices (associados a um campo) + credenciais PSK por device (`device_credentials`, AES-256-GCM em repouso). As `device_credential.*` são internas — ausentes de `routes.json`, só chamáveis via `ServiceClient::invoke` por outro serviço. |
| `device_config_service` | `device_config.get/update` | Config de cada device (`device_configurations`, 1:1 com o device, `version` controlada pelo banco). `update` é *merge patch* (RFC 7396), exposto como `PATCH /devices/{id}/config`; para `weather_station` real valida o JSON Schema estrito, os `sensor_id` de `onboard[]` e as regras de `triggers[]`. |
| `firmware_service` | `firmware_image.create/list/withdraw`, `firmware_target.set/retry`, `firmware_ota.set`, `firmware.status` | Registro de imagens de firmware e alvo por device (OTA, `docs/Plano_OTA.md`). Só admin. Entrega a imagem do alvo à própria estação por CoAP/DTLS (`GET /fw`, porta 5690/udp, PSK do device). `firmware.offer` (interna): a oferta que a ingestão põe no `2.04`. |
| `sensor_service` | `sensor.list/get/create/update/delete` | CRUD de sensores (associados a um device). |
| `sensor_reading_service` | `sensor_reading.list/get` | Somente leitura (append-only) — consulta de leituras por sensor/janela de tempo. |
| `persistence_service` | — | Persistência assíncrona (bridge para eventos `request.completed`/`metrics.snapshot` publicados pelo gateway). |
| `ingestion_service` | — (cliente puro) | Servidor CoAP/DTLS (libcoap, PSK) que recebe packs SenML JSON (Content-Format 110) de devices e do `SensorSimulatorService`. Identifica o device pela PSK (`4.03` se o `bn` não bate), descarta sensores de outro device, converte unidades e publica em lote no RabbitMQ: leituras na fila `sensor_readings`, diagnósticos e `config_span` na fila `device_telemetry`. No `2.04`, devolve a config nova quando o `cfg_version` declarado está atrás (D11 do `docs/Plano_Telemetria.md`). Sem config a enviar, a um device que declara `ota`, devolve a oferta de firmware que o `firmware_service` decide (`docs/Plano_OTA.md` §5). Sem conexão direta ao Postgres. |
| `reading_writer_service` | — (worker puro) | Consome as filas `sensor_readings` e `device_telemetry` e grava `sensor_readings` (idempotente via `UNIQUE(sensor_id, timestamp)`), `device_telemetry`, `device_config_spans` e `devices.last_seen`. Sem `ServiceClient`/capability no gateway — não expõe nada, só processa as filas. |
| `example_service` | — | Serviço de exemplo/echo para desenvolvimento e testes manuais do broker. |

Todos seguem o mesmo padrão: `App<Nome>Service.cpp` implementa a lógica, registra as capabilities no `ServiceGateway` via `ServiceClient`, e delega persistência para `src/shared/repository/` + `src/shared/database/` (PostgreSQL via libpqxx). Exceções: `ingestion_service` (`ServiceClient` só como cliente, sem capabilities próprias) e `reading_writer_service` (nem se conecta ao gateway).

Fora dessa tabela, `SensorSimulatorService` (`src/services/sensor_simulator_service/`) é uma
ferramenta **standalone**, deliberadamente fora do compose principal (ver
`docs/Plano_SensorSimulatorService.md`) — gera leituras simuladas e as envia por
CoAP/DTLS pro `ingestion_service`, útil pra testar o pipeline sem hardware real.

## Service broker (`src/service_broker/`)

- **`ServiceGateway`** — núcleo do broker: registro/roteamento de serviços, ciclo de vida de requests (`queued → in_flight → completed/failed/timed_out`), métricas, health.
- **`HttpGateway`** — servidor HTTP (cpp-httplib) que expõe os endpoints REST e converte requisições em `LambdaEvent`.
- **`Auth/AuthMiddleware`** — autenticação por API key ou JWT (HS256), injeta identidade no `LambdaContext`. Com JWT, o `admin` vê tudo e os outros usuários só as fazendas de que são membros (`farm_members`, com papel `owner`, `operator` ou `viewer` em cada uma; o `owner` também gerencia os membros da fazenda; `docs/Plano_Acesso_Fazendas.md`). Uma API key não é membro de nada: não vê fazendas, talhões, devices nem sensores.
- **`Services/EventRouter`** — roteamento dinâmico de capability por `método + path`, com condições, fallback e CRUD de regras via HTTP (`/routes`).
- **`Services/EventBus`** — pub/sub interno assíncrono (worker em background), usado para eventos internos (ex: `request.completed`, `metrics.snapshot`).
- **`Config/GatewayConfig`** — configuração por capability (timeout, estratégia de load balancing, limites), com persistência.

Os schemas que o gateway confere antes de despachar estão em `src/service_broker/schemas/README.md`.

## Código compartilhado (`src/shared/`)

- **`types/`** — contrato canônico `LambdaEvent`, `LambdaContext`, `ServiceResult`.
- **`utils/json_helper.h`** — wrapper fino sobre RapidJSON: `JsonObj` (builder fluente para montar objetos), `getString/getInt/getObject/getArray/...` (leitura tipada e segura de campos), `docToString`.
- **`utils/metrics.h`** — `MetricsTracker` (latência avg/p99, taxa de erro, timeouts por capability, ring buffer de amostras).
- **`utils/response_helper.h`**, **`lambda_params_helper.h`**, **`profiler.h`**, **`logger.h`** (spdlog).
- **`validator/`** — validação de schema JSON (valijson) para payloads de request/config.
- **`database/`** — acesso PostgreSQL (libpqxx).
- **`repository/`**, **`service/`** — camadas de domínio por recurso (farm, field, device, sensor, etc.), usadas pelos microserviços correspondentes.
- **`config/`** — configuração geral (dotenv).

## Modelo de dados

PostgreSQL com PostGIS (geolocalização), com migrations Flyway em `db/migrations/` (V1–V16). Hierarquia: `farms → fields → devices → device_configurations` / `sensors → sensor_readings`. Do lado do device: `device_credentials` (PSK), `device_telemetry` (diagnóstico por envio, JSONB, retenção de 90 dias), `device_config_history` e `device_config_spans` (qual config produziu cada leitura) e a view `device_liveness`. `sensor_readings` ainda não é particionada nem usa TimescaleDB: o `docs/Plano_DB_IOT_Sensors.md` registra o desenho e por que ficou para depois.

## Ingestão de dados de sensores

Pipeline de escrita desacoplado do CRUD via HTTP, implementado e validado ponta a ponta:
`Device/SensorSimulatorService --CoAP/DTLS--> IngestionService --> RabbitMQ -->
ReadingWriterService --> banco`. Autenticação por device via PSK
(`device_credentials`, AES-256-GCM em repouso). Inclui um `SensorSimulatorService`
standalone para desenvolvimento enquanto o hardware físico não está pronto (gera
leituras simuladas, dispara via `POST /simulate/{device_id}/trigger` — ver coleção
Bruno). Ver `docs/Plano_Ingestion.md`, `docs/Plano_Ingestion_Implementacao.md` (detalhamento
+ runbook de como subir tudo localmente) e `docs/Plano_SensorSimulatorService.md`.

**Pendente** (com prioridade em `docs/Backlog.md`): faixas plausíveis no `IngestionService`
(ex.: umidade acima de 100 %), invalidação de credencial em tempo real (hoje poll de 60 s em
vez de evento) e a tabela `device_packets` para detectar pacotes perdidos pelo `seq`.

## Coleção de requisições (Bruno)

O diretório `bruno/IoT Sensor API/` contém uma coleção [Bruno](https://www.usebruno.com/) com as requisições HTTP de cada endpoint (Farms, Fields, Devices, Sensors, etc.), prontas para importar e testar o gateway manualmente. Abra a pasta `bruno/IoT Sensor API/` diretamente no Bruno.

## Observabilidade (Prometheus + Loki + Grafana)

O gateway expõe métricas em `GET /metrics/prometheus` (formato texto do Prometheus) além
do `GET /metrics` em JSON. Logs estruturados JSON já são escritos por padrão (`stdout` +
arquivo rotativo `logs/rdws-gateway.log`, sem configuração extra). Duas pilhas de
observabilidade, uma por ambiente — nunca dividem dados entre si e têm ciclo de vida
diferente:

| | QA (homelab) | dev (sua máquina) |
|---|---|---|
| Arquivo | `docker-compose.qa-observability.yml` | `docker-compose.dev-observability.yml` |
| Ciclo de vida | sempre no ar (`restart: unless-stopped`) | sob demanda — sem `restart:`, sobe só quando precisar |
| Prometheus escrapa | `gateway:3001` via DNS interno do Compose | `host.docker.internal:3001` (gateway roda nativo no host) |
| Promtail coleta logs | `stdout` dos containers via Docker service discovery | arquivo `logs/rdws-gateway.log` montado read-only |
| Portas (no host) | Prometheus 9091, Loki 3100, Grafana 3300 | Prometheus 9091, Loki 3101, Grafana 3301 |

Datasources e um dashboard inicial (`RDWS Gateway — Overview`) já vêm provisionados via
arquivo (`infra/grafana/provisioning/`) — nada pra configurar manualmente na UI do
Grafana.

### Usando em dev

1. Rode o gateway localmente como sempre (task `run-gateway` do VS Code, ou direto):
   ```bash
   ./build/src/service_broker/service_gateway_http 8080 3001 /tmp/service_gateway.sock
   ```
2. Suba a pilha de observabilidade só quando for investigar algo:
   ```bash
   docker compose -f docker-compose.dev-observability.yml up -d
   ```
3. Acesse o Grafana em [http://localhost:3301](http://localhost:3301) (`admin`/`admin` no
   primeiro acesso — ou defina `GRAFANA_ADMIN_PASSWORD` antes do `up`). O dashboard
   `RDWS Gateway — Overview` já mostra métricas (Prometheus) e logs (Loki) do gateway
   local. Prometheus cru em [http://localhost:9091](http://localhost:9091).
4. Quando terminar, derrube pra não deixar consumindo recursos à toa:
   ```bash
   docker compose -f docker-compose.dev-observability.yml down
   ```

### Usando em QA

**Sobe a cada deploy**: o `deploy-qa.yml` roda o `up -d` do
`docker-compose.qa-observability.yml` depois do app e reinicia o promtail e o Grafana, para os
bind mounts (dashboards, regras de alerta, config do promtail) apontarem para o checkout atual
do runner e os alertas provisionados serem relidos. À mão, o mesmo comando:

```bash
docker compose -f docker-compose.qa-observability.yml --env-file .env.qa up -d
```

- Precisa do `docker-compose.qa-app.yml` já rodando antes (Prometheus escrapa o gateway
  pela rede do Compose).
- Mesmo `.env.qa` que os outros compose de QA já usam — nenhuma variável nova.
- Acesse via Tailscale: Grafana em `http://fedora-server:3300`, Prometheus em
  `http://fedora-server:9091`.
- À mão, só se derrubou a pilha fora de um deploy.

**Dica pra quem está começando com Docker**: `up -d` sobe em background; `docker compose
-f <arquivo> ps` mostra se os containers subiram e o status; `docker compose -f
<arquivo> logs -f <serviço>` (ex. `grafana`) mostra o log ao vivo de um container
específico se algo não aparecer no navegador.

Ver `docs/Plano_Deployment.md` §3 para os detalhes de infraestrutura e a decisão de
design por trás da separação dev/QA.

### Rodando o SensorSimulatorService contra o QA

`sensor_simulator_service` é uma ferramenta standalone (ver tabela de microserviços acima) e não
faz parte de nenhum `docker-compose.qa-*.yml`. Desde 2026-10-06 quem o sobe é o
`scripts/qa_simulators.sh`, chamado no fim do `deploy-qa.yml` ou à mão no homelab:

```bash
scripts/qa_simulators.sh            # usa o .env.qa
```

- Um container por device com `devices.is_simulated = true` no `rdws_qa`. Criar ou apagar um
  device simulado basta para a próxima execução subir ou derrubar o container dele.
- Porta de controle (`POST /simulate/{device_id}/trigger`) = 9100 + id, a mesma que a coleção
  Bruno calcula.
- Cada device guarda o buffer de leituras não enviadas num volume próprio
  (`rdws_qa_sim_data_NN`), e os logs vão para o Loki com o label `rdws.env=qa`.
- Detalhes (imagem, rede, variáveis) no cabeçalho do script.

Duas pegadinhas que já bateram aqui, para quem rodar um container à mão:

- **`DB_PORT=5432`, não `5433`** — `5433` é só o mapeamento pro host
  (`docker-compose.qa-db.yml`); dentro da rede Docker o Postgres escuta na porta padrão.
- **`INGESTION_HOST` tem que ser `ingestion_service`** (nome do serviço no compose, DNS
  interno) — o default do binário é `localhost`, que dentro do próprio container do
  simulador não aponta pra lugar nenhum (gera `DTLS: coap_socket_recv: ICMP: Connection
  refused` no log, fácil de confundir com bloqueio de firewall).

Se depois de um trigger (`curl -X POST http://localhost:91<id>/simulate/<id>/trigger`)
nada aparecer no Grafana, siga a cadeia até achar onde parou:

```bash
docker logs rdws_sim_device_<id>_qa --tail 30              # simulador enviou?
docker exec rdws_rabbitmq_qa rabbitmqctl list_queues \
  name messages messages_ready messages_unacked             # chegou na fila?
docker logs rdws_reading_writer_qa --tail 30                # consumidor gravou?
docker exec -it rdws_postgres_qa psql -U rdws_user -d rdws_qa -c \
  "SELECT id, sensor_id, timestamp, value FROM sensor_readings ORDER BY timestamp DESC LIMIT 10;"
```

Se o dado já está no Postgres mas não aparece no dashboard, o problema é só a variável
`$device_id` (ou o intervalo de tempo) do painel "Sensor Readings" no Grafana — confirme
que o device triggerado está selecionado ali.

## Documentação de planejamento (`docs/`)

- `Backlog.md` — pendências do backend com prioridade (o do firmware fica em `rdws_weather_node/docs/Backlog.md`).
- `Plano_Telemetria.md` — contrato SenML com o device, diagnósticos (`device_telemetry`), config pelo `2.04` (D11) e saúde da frota.
- `Plano_Indices_Derivados.md` — o que a plataforma fornece aos índices derivados: a config de cada leitura (D1.1), a altitude do device e o fuso da fazenda (D7). O cálculo dos índices fica fora deste repositório.
- `Plano_API_REST.md` — endpoints/capabilities de cada microserviço e contrato de payload.
- `Plano_DB_IOT_Sensors.md` — modelo de dados, índices, particionamento e retenção.
- `Plano_Gateway_HTTP.md` — histórico de evolução do gateway HTTP (fases concluídas e roadmap).
- `Plano_Ingestion.md` — pipeline de ingestão de leituras (CoAP/DTLS → fila → escrita).
- `Plano_Ingestion_Implementacao.md` — detalhamento de implementação (IngestionService, RabbitMQ, ReadingWriterService) + runbook de como subir tudo localmente e disparar via Bruno.
- `Plano_DeviceCredentials.md` — provisionamento/rotação de credenciais PSK por device.
- `Plano_Alerting.md` — fronteira dos alarmes: triggers do device (Camada 1), plausibilidade e a cópia das leituras pela fanout. A avaliação de alarmes e a notificação ficam fora deste repositório.
- `Plano_Deployment.md` — dockerização e CI/CD para os ambientes dev local, QA homelab e prod VPS.
- `Plano_SensorSimulatorService.md` — plano da ferramenta `Sensor Simulator Service`, usada para simular dados de sensores enquanto o hardware físico não está disponível.
- `Plano_SensorSimulatorService_Implementacao.md` — detalhamento de implementação (device_credentials, is_simulated, cliente CoAP/DTLS).

## Current structure

- `CMakeLists.txt`: configuração raiz e dependências (GoogleTest, cpp-httplib, spdlog, RapidJSON, tl::expected, valijson via FetchContent).
- `src/service_broker/`: gateway HTTP + broker de mensagens entre microserviços.
- `src/services/`: microserviços de domínio (ver tabela acima).
- `src/shared/`: código compartilhado (tipos, utils, validação, banco, repositórios).
- `tools/new_subproject.sh`: gerador de novos subprojetos.

## Dependencies

| Biblioteca | Utilização | Instalação |
|---|---|---|
| `cmake` ≥ 3.20 | Build system | `sudo apt install cmake` |
| `gdb` | Debug (VS Code) | `sudo apt install gdb` |
| `libssl-dev` | HMAC-SHA256 (JWT), AES-256-GCM (`device_credentials` em repouso) e backend DTLS/TLS do `libcoap`/`rabbitmq-c` | `sudo apt install libssl-dev` |
| `libpqxx` | Acesso PostgreSQL | via CMake config ou `pkg-config` (ver `CMakeLists.txt`) |

As restantes dependências (GoogleTest, cpp-httplib, spdlog, RapidJSON, tl::expected, valijson, `libcoap`, `rabbitmq-c`) são descarregadas e compiladas automaticamente via CMake FetchContent na primeira build — estático, sem pacote `apt` adicional além do `libssl-dev` acima.

**Dependência de runtime (não de build)**: `ingestion_service`/`reading_writer_service` precisam de um broker RabbitMQ acessível (`RABBITMQ_HOST`/`PORT`/`USER`/`PASSWORD`) para funcionar — não é baixado pelo CMake, é um serviço externo. Localmente, suba `docker-compose.dev-mq.yml` (instância descartável, sem `restart:` — task `docker-up-dev-mq` no VS Code faz isso, `docker-down-dev-mq` derruba); em QA é o `docker-compose.qa-mq.yml` (sempre no ar, credenciais via `.env.qa`). `docs/Plano_Ingestion_Implementacao.md` tem o runbook completo.

## Build and tests

```bash
# Instalar dependência de sistema necessária
sudo apt install libssl-dev

cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

## Debugging (VS Code)

Requer `gdb` instalado (`sudo apt install gdb`).

Todas as configurações de debug (`.vscode/launch.json`) rodam a partir de `build-debug/`
(separado do `build/` usado em "Build and tests" acima) e têm `cmake-build`
(`.vscode/tasks.json`) como `preLaunchTask` — ou seja, o F5 já compila em Debug antes de
rodar, não precisa compilar na mão primeiro.

`.vscode/launch.json` tem uma configuração por serviço, em duas variantes cada:

- **`<Serviço> (--dev)`** — modo dev standalone (não conecta em broker nenhum).
- **`<Serviço> (<service_id>_001)`** — conecta no gateway local via
  `unix:///tmp/rdws_gateway.sock` (ex. `Device Service (device_001)`).

Mais 4 variantes do **Gateway HTTP** (`porta 8085`/`3001`, socket
`/tmp/rdws_gateway.sock`): plain, with persistence (`routes.json`), API key auth, JWT
auth.

E ~10 **compounds** prontos combinando gateway + serviços pra cenários comuns — os mais
usados:

- **Gateway + All IoT Services (JWT)** — sobe o gateway (modo JWT) + os 8 serviços de
  domínio (auth, farm, field, device, device_config, sensor, sensor_reading, persistence) de
  uma vez.
- **Gateway + Device + Sensor Stack** — só o subconjunto device/device_config/sensor/
  sensor_reading, pra trabalhar numa área sem subir tudo.
- **Gateway + Auth + Farm + Field**, **Gateway + Auth**, **Gateway + N Services**
  (variantes com `example_service`) — combinações menores para depuração pontual.

`.vscode/tasks.json` também tem tasks equivalentes fora do debugger (`run-gateway`,
`run-auth-service`, `run-farm-service`, etc. — mesmos binários/args, sem `gdb`), além de
`run-sensor-simulator-service` (pede o `device-id` via prompt do VS Code, escolhe a
porta de controle automaticamente como `9100 + device-id`, e usa `flock` pra recusar
subir duas instâncias do mesmo device ao mesmo tempo) e `run-tests` (`ctest`).

**Ordem de inicialização:** o gateway deve estar no ar antes de qualquer serviço
conectar. Um compound já lança na ordem certa, mas não espera o gateway sinalizar
"pronto" antes de disparar o próximo — se algum serviço falhar ao conectar no início,
aguarde o gateway logar `Gateway ready` (linha final do startup, depois de TCP + UNIX +
HTTP no ar) e reinicie só aquele serviço.

## Create a new subproject

```bash
./tools/new_subproject.sh auth
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

Result:

- `src/auth/CMakeLists.txt`
- `src/auth/auth.hpp`
- `src/auth/auth.cpp`
- `src/auth/main.cpp`
- `src/auth/tests/CMakeLists.txt`
- `src/auth/tests/auth_test.cpp`

## Versões

A versão da solução é a **tag git** `vMAJOR.MINOR.PATCH` (SemVer) no `main`, e é a fonte única:
nenhum arquivo do repositório guarda o número.

- **Numeração:** `v0.x` enquanto a API ainda muda; a `v1.0.0` vem quando o contrato da API ficar
  estável. A Fase 13a (`public_id`) saiu na `v0.2.0`, com `apiVersion` 2.
- **Como a versão chega aos binários:** `scripts/rdws_version.sh` faz `git describe` só com as
  tags SemVer (`v0.1.0`, `v0.1.0-3-g1a2b3c4` três commits depois, `-dirty` com alterações sem
  commit, `v0.0.0-dev+g<sha>` sem tag). Os binários a leem por `rdws::version()`: a variável de
  ambiente `RDWS_VERSION` quando existe, senão a compilada (`rdws::kVersion`, do
  `rdws_version.h` que o CMake gera). Na imagem Docker, onde não há `.git`, o CI passa a versão
  como `--build-arg RDWS_VERSION`, que vira `ENV RDWS_VERSION` na última camada: fora da
  compilação, para o CI de um merge reaproveitar a compilação do PR (a versão muda a cada
  commit). Fora do Docker, a versão é calculada quando o CMake configura: depois de um commit ou
  de uma tag nova, rode o `cmake` de novo.
- **Versão da API**, à parte: `rdws::kApiVersion` (hoje `7`: o papel `owner` da fazenda, desde a RDWS-349; `6`: cada usuário vê só as fazendas de que
  é membro, desde a RDWS-344; `5`: a área do campo é `area_ha`, desde a RDWS-332; `4`: a config do device usa o UUID do sensor, desde a RDWS-322; `3`: deletes só com
  `?preview=false`, desde a RDWS-251; `2`: ids públicos em UUID, desde a Fase 13a). Só sobe quando o
  contrato da API quebra, então clientes como o `rdws_web` dependem dela, e não de cada versão da
  solução.
- **Onde ver:** `GET /status` do gateway (`version` e `apiVersion`), a versão com que cada
  serviço se registra no gateway, o log de partida do `ReadingWriterService` e a tag das imagens
  no GHCR.
- **Banco:** o schema tem versão própria, a da última migration do Flyway (`db/migrations`),
  registrada em cada entrada do `CHANGELOG.md`.

### Lançar uma versão

1. No `CHANGELOG.md`, renomeie a seção "Não lançado" para a versão e a data, e confira o quadro
   de compatibilidade.
2. Commit no `main` (via PR, como sempre).
3. Tag anotada no commit do `main` e push da tag:

   ```bash
   git switch main && git pull
   git tag -a v0.1.0 -m "v0.1.0"
   git push origin v0.1.0
   ```

4. O push da tag dispara o CI (`ci.yml`), que publica as imagens no GHCR também com a tag
   `:v0.1.0` e republica a `:qa`, agora construída com a versão da tag. O deploy de QA só roda
   sozinho depois do CI do `main` (que já rodou no merge do mesmo commit): para o QA mostrar a
   versão da tag no `GET /status`, rode o **Deploy QA** à mão (Actions → Deploy QA → Run
   workflow, com o `image_tag` padrão `qa`) depois que o CI da tag terminar.

## Licença

O projeto usa duas licenças, indicadas em cada arquivo-fonte pelo cabeçalho SPDX
(`SPDX-License-Identifier`):

| O quê | Licença | Texto |
|---|---|---|
| Bibliotecas compartilhadas (`src/shared/`), inclusive o client do service broker (`src/shared/broker/`: `ServiceClient` e `ServiceIdentity`) | Apache-2.0 | [`src/shared/LICENSE`](src/shared/LICENSE) |
| Todo o resto: serviços, service broker, scripts, migrations, infra e documentação | AGPL-3.0-only | [`LICENSE`](LICENSE) |

Na prática: quem roda uma versão modificada dos serviços ou do broker e a oferece pela rede
precisa disponibilizar o código-fonte dela (AGPL). As bibliotecas compartilhadas e o client
do broker são permissivas (Apache-2.0), para que serviços próprios possam usá-las e
conversar com o gateway sem herdar a AGPL.

O código em `src/third_party/` mantém a licença original de cada projeto (arquivos `LICENSE`
de cada pasta).

### Usar as bibliotecas compartilhadas em outro projeto

Um projeto de fora (um serviço próprio, que fala com o gateway) inclui o `rdws_us` como
subprojeto, por FetchContent ou submódulo numa tag, e linka só o que é Apache-2.0:

```cmake
FetchContent_Declare(rdws_us GIT_REPOSITORY https://github.com/RDMSE/rdws_us.git GIT_TAG v0.2.0)
FetchContent_MakeAvailable(rdws_us)
target_link_libraries(meu_servico PRIVATE rdws_broker_client rdws_shared_database)
```

Incluído assim, o `rdws_us` compila só `src/shared` e `src/third_party` (`RDWS_SHARED_ONLY`,
ligado por padrão para quem inclui): nada do gateway nem dos serviços, e o `BUILD_TESTING` do
projeto de fora não muda. No próprio repositório, `-DRDWS_SHARED_ONLY=ON` faz o mesmo. O
`tests/consumer/` é esse uso mínimo, compilado no CI.

Copyright © 2026 Rafael Dias.
