# Dockerização + CI/CD (dev local / QA homelab / prod VPS)

## Contexto

Hoje todos os serviços (`auth_service`, `farm_service`, `field_service`, `device_service`,
`device_config_service`, `sensor_service`, `sensor_reading_service`, `persistence_service`)
rodam como binários C++ soltos, iniciados manualmente (ou via `.vscode/launch.json`) e
conectados ao `service_gateway_http` (broker) por socket UNIX/TCP. Não existe Docker,
CI/CD, nem separação de ambientes — só o fluxo local via CMake.

O objetivo é introduzir três ambientes sem tocar no fluxo local:

- **dev**: este notebook — continua exatamente como está (CMake + launch.json), sem
  Docker, apontando pro Postgres remoto do homelab (`fedora-server` via Tailscale) num
  banco próprio (`rdws_dev`).
- **QA**: o homelab — push no GitHub → Actions (runner self-hosted no próprio homelab)
  builda imagens, publica no GHCR e sobe via `docker compose` ali, contra o banco
  `rdws_qa`. É o ambiente de integração contínua, sempre no ar.
- **prod**: promoção da mesma imagem (já validada em QA) → deploy via SSH numa VPS
  Digital Ocean de 1GB (2GB depois), rodando tudo (serviços + Postgres + Prometheus +
  Grafana) num único `docker-compose.yml` com limites de memória ajustados, banco
  `rdws_prod`.

Motivação: arquitetura já é desacoplada (broker + serviços via socket/TCP), então é o
ponto natural para conteinerizar sem reescrever nada — só empacotar o que já existe.

## Escopo desta primeira fase

Começar simples (docker-compose), sem Swarm/k8s — migração para orquestrador mais
complexo fica para depois, sem jogar fora as imagens/Dockerfiles construídos agora.

**Primeiro passo concreto**: dockerizar só o gateway (`service_gateway_http`), como prova
de conceito — valida o Dockerfile multi-stage (CMake + libpqxx + libssl) e o entrypoint
antes de replicar o padrão pros demais serviços.

## 1. Dockerfiles

Um `Dockerfile` multi-stage por serviço (ou um Dockerfile parametrizado reaproveitado
via `--build-arg SERVICE=auth_service`, a decidir na implementação — mais simples de
manter é um único Dockerfile genérico dado que todos os serviços seguem o mesmo padrão
de build CMake e mesma lista de dependências):

- **Stage build**: imagem com toolchain C++20 + CMake + libpqxx-dev + libssl-dev,
  roda `cmake -S . -B build -DBUILD_TESTING=OFF && cmake --build build --target <service>`.
- **Stage runtime**: imagem slim (ex. `debian:bookworm-slim`) só com libpqxx/libssl
  runtime + o binário copiado de `build/bin/<service>`.
- Entrypoint recebe os args posicionais que os serviços já esperam, mas em container usa
  a forma **TCP** (`<serviceId> <machineName> tcp://gateway:3001`) em vez de socket UNIX —
  ver justificativa na seção 2. Endereço configurável via env var no compose
  (`SERVICE_ID`, `GATEWAY_ADDRESS`).
- Dockerfile próprio para o broker (`service_gateway_http`), expondo `PORT` (8080, HTTP)
  e a porta TCP do gateway (ex. 3001) usada pelos serviços para se registrar.
- Dockerfile para migrations: imagem oficial `flyway/flyway`, montando `db/migrations`
  e `db/flyway.toml`, rodado como job (`docker compose run migrate`) antes de subir os
  serviços.
- `IngestionService` e `ReadingWriterService` (ver `Plano_Ingestion.md`) seguem o mesmo
  padrão genérico de Dockerfile dos demais serviços. **`SensorSimulatorService` fica de
  fora** — será uma aplicação completamente separada (no máximo com conexão direta ao
  banco), sem entrar no compose principal; vale um plano próprio para ele mais adiante.

## 2. docker-compose

- **`docker-compose.qa-db.yml`** + **`docker-compose.qa-app.yml`** (homelab): banco
  (Postgres/PostGIS) e app (broker + demais serviços, Prometheus, Grafana) em arquivos
  separados, mesmo projeto/rede Compose (`name: rdws_qa` em ambos) — ciclo de vida
  independente, redeploy do app (`pull && up -d` no app) nunca reinicia/derruba o banco
  por engano. Env vars apontando pro banco `rdws_qa`. Ambiente dev (notebook) não usa
  compose para o app — continua no fluxo CMake local; só o banco (`rdws_dev`) é
  containerizado (`docker-compose.dev-db.yml`), separado do de QA.
- **Broker ↔ serviços via TCP, não socket UNIX**: o socket UNIX só funcionaria entre
  containers via volume compartilhado — frágil (single-host, single-instância do broker,
  quebra em k8s/múltiplos hosts). O broker já suporta conexão via `tcp://host:port` além
  de `unix://` (nenhuma mudança de código necessária); em `docker-compose` os nomes dos
  serviços já funcionam como hostname DNS interno (ex: `tcp://gateway:3001`), o que
  também deixa o caminho pronto para uma futura migração a k8s. Socket UNIX continua
  sendo o padrão fora de container (uso em dev local sem Docker).
- **`docker-compose.prod.yml`** (VPS): mesma topologia, mas com `deploy.resources.limits`
  de memória por serviço pensando no teto de 1GB total (Postgres com `shared_buffers`
  reduzido, Prometheus com `--storage.tsdb.retention.time` curto, ex. 3-7 dias) — e um
  comentário indicando que os limites sobem quando a VPS for pra 2GB. Banco `rdws_prod`.
- Ambos herdam de um `docker-compose.base.yml` opcional para evitar duplicação (serviços,
  imagens, healthchecks), com overrides só de recursos/replicas/env por ambiente.

## 2.1 Banco de dados — três instâncias Postgres, todas containerizadas

Homelab reformatado (ambiente limpo) e acessado agora via **Tailscale** (MagicDNS) —
o hostname continua `fedora-server`, só que resolvido pela rede Tailscale em vez do
`.local` (mDNS) anterior. Isso substitui `DB_HOST=fedora-server` por
`DB_HOST=fedora-server` (ou o IP Tailscale) em toda configuração, e também simplifica o
acesso do notebook/CI ao homelab (mesma rede virtual, sem depender de estar na LAN física).

- **`rdws_dev`**: instância própria Postgres containerizada no homelab, usada pelo
  ambiente dev (notebook, fluxo local sem Docker) via Tailscale.
- **`rdws_qa`**: instância própria Postgres containerizada no homelab, em
  `docker-compose.qa-db.yml` (mesma máquina do runner self-hosted, mas container isolado
  do de `rdws_dev` — cada um com seu próprio volume de dados e projeto Compose distinto).
- **`rdws_prod`**: instância própria Postgres containerizada na VPS Digital Ocean,
  isolada das demais.

Três containers Postgres distintos (não instância única com múltiplos databases) — mais
simples de isolar recurso/backup por ambiente, ao custo de rodar 2 instâncias no mesmo
homelab (aceitável, já que o homelab não tem o teto de memória apertado da VPS de 1GB).
- Migrations (Flyway) rodam uma vez por banco/ambiente — mesmo `db/migrations/`, `.toml`
  com env vars diferentes por ambiente (`DB_NAME=rdws_dev|rdws_qa|rdws_prod`).

## 2.2 Exposição pública do CoAP (devices reais)

Devices com firmware Zephyr (`rdws_weather_node`) não rodam Tailscale, então o
`IngestionService` precisa ser alcançável por um endpoint UDP público assim que houver
hardware fora da LAN de casa (Wi-Fi em campo ou NB-IoT, que sai sempre pela rede da
operadora). **A VPS é a porta de entrada pública de todos os ambientes**, mas o QA
continua inteiro no homelab:

| Ambiente | Onde roda o `IngestionService` | Como o device chega |
|---|---|---|
| dev (bancada) | notebook ou homelab | LAN direto (`fedora-server:5684`), sem VPS |
| QA | homelab (compose de QA, junto do RabbitMQ e do `rdws_qa`) | VPS `:5685` → relay UDP → `fedora-server:5684` via Tailscale |
| prod | VPS (`docker-compose.prod-app.yml`) | VPS `:5684` |

**Entrega de firmware (OTA, `Plano_OTA.md`):** o `firmware_service` tem porta própria, com a mesma PSK
da ingestão, e chega pelo mesmo caminho:

| Ambiente | Onde roda | Como o device chega |
|---|---|---|
| dev (bancada) | notebook ou homelab | LAN direto (`fedora-server:5690`) |
| QA | homelab (compose de QA) | VPS `:5691` → relay UDP → `fedora-server:5690` via Tailscale |
| prod | VPS | VPS `:5690` |

O relay, o firewall e o compose de prod só entram quando a primeira estação fora da LAN for atualizada;
até lá, só a bancada usa a porta.

- **VPS entra no tailnet** — o device não precisa, a VPS sim. É o que permite o relay de
  QA alcançar o homelab sem expor nada da rede de casa.
- **Relay de QA é "burro"** (nginx `stream` com `listen 5685 udp` ou `socat`): só repassa
  datagramas, sem conhecer PSK nem terminar DTLS — o DTLS continua ponta a ponta entre
  device e `IngestionService`. Custo de memória desprezível no teto de 1GB da VPS. O IP
  de origem real do device se perde no relay, o que não importa: a identidade vem da
  `psk_identity` do handshake.
- **Por que não mover o `IngestionService` de QA pra VPS**: publicaria no RabbitMQ do
  homelab atravessando o tailnet — dependência entre redes no caminho crítico, e mistura
  ambientes na mesma máquina. Com o relay, QA segue isolado e o que o `deploy-qa.yml`
  sobe continua valendo sem mudança.
- **Alternativas descartadas**:
  - *Tailscale Funnel* — só expõe TCP (HTTPS/TLS), não UDP.
  - *Port-forward no roteador de casa* — CGNAT comum nas operadoras, IP dinâmico
    (exigiria DDNS) e expõe a rede doméstica.
- **Hardening da porta UDP exposta** (vale para QA e prod):
  - HelloVerifyRequest (cookie DTLS) ativo contra amplificação/spoofing — padrão no
    libcoap, confirmar no servidor.
  - Rate limit por IP de origem no firewall da VPS (nftables); só `5684/udp` e
    `5685/udp` abertos além do SSH (mais `5690/udp` e `5691/udp`, da entrega de firmware, quando
    ligados; o limite deles precisa deixar passar um download, um pedido por ida e volta).
  - Portas distintas e conjuntos de PSK distintos por ambiente (`rdws_qa` × `rdws_prod`)
    — device de QA nunca autentica em prod.
- **NB-IoT (futuro)**: o endpoint é o mesmo, mas o NAT da operadora expira rápido
  (às vezes < 1 min) e troca IP/porta entre envios, derrubando a sessão DTLS e forçando
  handshake completo a cada acordada. Mitigação: **DTLS Connection ID (RFC 9146)** —
  suportado pelo mbedTLS do Zephyr; verificar suporte no libcoap com o backend usado pelo
  `IngestionService` (suspeita: CID só nos backends Mbed TLS/tinydtls, não OpenSSL). O
  relay de QA é transparente a CID (só repassa datagramas).

## 2.3 Topologia de produção

Na VPS, quatro composes no mesmo projeto (`name: rdws_prod`), cada um com seu ciclo de vida; o
`deploy-prod.yml` sobe na ordem abaixo:

| Compose | Containers | Portas publicadas | Teto de memória |
|---|---|---|---|
| `docker-compose.prod-db.yml` | `postgres` (PostGIS) + `migrate` (Flyway, job) | nenhuma | 384M |
| `docker-compose.prod-mq.yml` | `rabbitmq` (fila `sensor_readings`) | nenhuma | 320M |
| `docker-compose.prod-app.yml` | `gateway` | `3001/tcp` (API HTTP) | 96M |
| | 8 serviços de domínio (auth, farm, field, device, device_config, sensor, sensor_reading, persistence) | nenhuma | 48M cada |
| | `ingestion_service` | `5684/udp` (CoAP/DTLS, leituras) | 48M |
| | `reading_writer_service` (worker, sem gateway) | nenhuma | 48M |
| | `firmware_service` | `5690/udp` (CoAP/DTLS, `GET /fw`) | 64M, 0,5 CPU |

- Caminho de uma leitura: estação → `5684/udp` → `ingestion_service` → RabbitMQ →
  `reading_writer_service` → Postgres. O `firmware_service` lê as imagens do volume
  `firmware_images`, preenchido pelo `scripts/fw_publish.py` do `rdws_weather_node`.
- Postgres, RabbitMQ e a porta 8080 do gateway ficam só na rede do Docker: inspeção por túnel SSH.
- **RabbitMQ:** o alarme de memória (que bloqueia todos os publishers) é calculado sobre a RAM da
  máquina, não sobre o teto do container. O compose informa o teto
  (`total_memory_available_override_value`) e põe o alarme em 80% dele. Com o padrão de 40%, um
  broker ocioso (120–160 MB; ~200 MB durante a subida) já passa do limite, e a ingestão recebe
  timeout em todo publish. O smoke test local da RDWS-273 pegou exatamente isso com o teto de 256M.
- **RabbitMQ, nome do nó fixo (`hostname: rabbitmq`, QA e prod):** o broker guarda usuários,
  policies e mensagens em `/var/lib/rabbitmq/mnesia/rabbit@<hostname>`. Sem hostname fixo ele é o id
  do container, e um container recriado (imagem nova, ambiente ou memória mudados) começava numa
  pasta vazia do mesmo volume, sem os usuários criados à mão e sem as mensagens que estavam na fila.
  O QA perdeu assim um usuário na rotação de 2026-12-14 e já tinha três pastas de nó no volume.
- **Memória (medida no smoke test local, 2026-12-10):** uso real de ~275 MB com tudo ocioso
  (Postgres ~105, RabbitMQ ~137, gateway ~6, cada serviço 2–3). A soma dos tetos é ~1,34 GB, acima
  do 1 GB da VPS: os tetos são limites, não reserva, e cabe com folga enquanto a carga for baixa.
  Com Prometheus/Grafana em prod, ou carga real, ir para os 2 GB e subir os tetos.
- Fora do compose, antes da primeira estação em prod: firewall com rate limit (§2.2) e as variáveis
  do Environment `production` (`.env.prod.example` lista todas, inclusive `RABBITMQ_USER` e
  `RABBITMQ_PASSWORD`).
- **Alertas de frota em prod:** o compose de produção não tem Grafana, então nenhum alerta de
  estação ("Silent station", "Restart loop") chega a ninguém. Antes da primeira estação em prod,
  subir um Grafana provisionado por arquivo só com o datasource Postgres (as duas regras de
  `infra/grafana/provisioning/alerting/fleet.yml` não usam o Prometheus), as regras e o contact
  point do Telegram (`TELEGRAM_BOT_TOKEN`/`TELEGRAM_CHAT_ID` no Environment `production`; um chat
  próprio de prod é só outro `TELEGRAM_CHAT_ID`). Sem porta publicada, por túnel SSH. Medir a memória
  no smoke test (estimativa: ~100 MB ocioso, cabe no 1 GB); Prometheus e Loki esperam os 2 GB.

## 3. Observabilidade ✅

- ✅ **`GET /metrics/prometheus`** no `service_gateway_http`
  (`src/service_broker/HttpGateway.cpp`) — reaproveita o `MetricsTracker` já existente
  (mesmos dados de `GET /metrics` em JSON) e o resumo de conexões/serviços de `GET
  /status`, formatados no padrão texto de exposição do Prometheus (`# HELP`/`# TYPE` +
  séries `rdws_gateway_requests_total`, `_errors_total`, `_timeouts_total`,
  `_latency_avg_ms`, `_latency_p99_ms` por capability, mais
  `rdws_gateway_active_connections`, `_pending_requests`, `_services_total`,
  `_services_healthy`) — sem lib nova, só um formatter (`formatPrometheusMetrics`,
  anonymous namespace no topo do arquivo). Endpoint público (mesmo padrão de
  `/status`/`/health`/`/connections` — nunca passa por `AuthMiddleware`).
- `prometheus-qa.yml`/`prometheus-dev.yml` com scrape config apontando pro gateway.
- Dashboard inicial no Grafana provisionado via arquivo (datasource + dashboard JSON
  versionados em `infra/grafana/`), evitando setup manual — ver detalhes abaixo.

### Dois stacks de observabilidade — dev e qa, separados

**Decisão de design**: um stack de observabilidade por ambiente
(`docker-compose.qa-observability.yml` / `docker-compose.dev-observability.yml`), não um
único compartilhado — QA nunca divide painel/dado com dev, e a forma de coletar métricas
e logs é fundamentalmente diferente entre os dois:

- **QA** (`name: rdws_qa`, mesma rede/projeto dos demais compose de QA): Prometheus
  escrapa `gateway:3001/metrics/prometheus` via DNS interno do Compose; Promtail usa
  Docker service discovery (`docker_sd_configs` + filtro por label
  `com.docker.compose.project=rdws_qa`) pra coletar `stdout` de todos os containers do
  projeto — sem mudança nenhuma no `logger.cpp`.
- **Dev** (`name: rdws_dev_obs`, projeto isolado): o gateway/serviços de dev rodam
  **nativos** (fora do Docker, via CMake) na mesma máquina onde esse compose roda — não
  há container pra escrapar via DNS interno nem via Docker SD. Prometheus usa
  `extra_hosts: host.docker.internal:host-gateway` pra alcançar o processo no host;
  Promtail lê o arquivo de log rotativo (`logs/*.log`, já escrito pelo `logger.cpp`)
  montado read-only, em vez de Docker SD.
- Portas diferentes por ambiente pra rodar os dois no mesmo host sem conflito: QA
  9090 (Prometheus) / 3100 (Loki) / 3300 (Grafana); dev 9091 / 3101 / 3301.
- **Ciclo de vida diferente por ambiente**: QA roda na homelab, sempre no ar
  (`restart: unless-stopped`, igual aos demais compose de QA). Dev roda na máquina do
  desenvolvedor e é **sob demanda** — sem `restart:` no
  `docker-compose.dev-observability.yml` — sobe só quando for investigar algo
  (`up -d`) e derruba depois (`down`); não faz sentido Prometheus/Loki/Grafana
  consumindo recursos da máquina de dev o tempo todo, nem voltando sozinhos a cada
  reinício do Docker Desktop.
- Grafana provisionado 100% via arquivo (`infra/grafana/provisioning/`) — datasources
  (`Prometheus`/`Loki`, UIDs fixos `rdws-prometheus`/`rdws-loki`) e um dashboard inicial
  (`gateway-overview.json`: painéis de serviços saudáveis, conexões ativas, requests/erros
  por capability, latência média, e um painel de logs via Loki) — zero setup manual na UI,
  os dois stacks reutilizam a mesma provisioning porque os nomes/UIDs dos datasources são
  idênticos nos dois `docker-compose.*-observability.yml`.

**Indicador de status por serviço no Grafana**: assim que o Prometheus faz scrape de um
alvo, ele gera automaticamente a métrica `up{job="..."}` (1 = respondendo, 0 = fora do
ar) para cada serviço/broker — sem esforço extra além do `prometheus.yml` já previsto.
Um painel *Stat* com essa métrica já dá um indicador verde/vermelho por serviço no
dashboard. Opcionalmente, dá pra enriquecer isso expondo no `/metrics` alguns dos dados
que o `MetricsTracker`/`ServiceMonitor` já calculam (serviços conectados, capabilities
registradas, taxa de erro) como gauges, indo além do simples "up/down".

**RabbitMQ observável no Grafana** — feito (2026-07-17): plugin `rabbitmq_prometheus`
habilitado nos `docker-compose.*-mq.yml` (com `prometheus.return_per_object_metrics =
true` em `rabbitmq.conf`, necessário pro label `queue=` aparecer nas métricas por fila),
job de scrape em `prometheus-dev.yml`/`prometheus-qa.yml` (dev via
`host.docker.internal:15692`, já que o RabbitMQ dev roda num projeto/rede Compose
separado do stack de observabilidade; qa via DNS interno `rabbitmq:15692`, mesmo
projeto), e painéis em `gateway-overview.json` (profundidade de fila, consumidores,
mensagens pendentes, filtrados por `queue="sensor_readings"`). Ponto de atenção validado
na `precision-m4400`: o UFW ali bloqueia por padrão o tráfego de contêiner-Docker para
portas do host (mesmo padrão já visto com a porta 3001) — qualquer porta nova publicada
que o Prometheus (também em container) precise alcançar via `host.docker.internal`
exige uma regra `ufw allow from 172.16.0.0/12 to any port <porta> proto tcp`.

**Backlog: alertas quando um serviço reinicia/cai** — hoje a única forma de saber que um
serviço caiu é olhando o dashboard manualmente (`up{job="..."}` no Prometheus, ou os
painéis de fila do RabbitMQ). Não existe Alertmanager no stack (nenhum
`docker-compose.*-observability.yml` sobe um, e o `ruler.alertmanager_url` do
`loki-config.yml` aponta pra uma porta que não existe — resquício de template, nunca
usado). Faltam: (1) subir um `alertmanager` no compose de observabilidade; (2) regras
básicas no Prometheus (`up == 0` por N minutos por serviço, `rabbitmq_queue_consumers ==
0` com fila crescendo, etc.); (3) decidir canal de notificação (Slack/e-mail/webhook).
Net-new work, não é bug — entra junto com o próximo ciclo de observabilidade.

**Nota**: com esse indicador via Prometheus + o Bruno cobrindo `/health` e `/status`
(coleção `bruno/IoT Sensor API/Gateway/Health.bru` e `Status.bru`), o
`service_gateway_monitor` (CLI interativo de debug) fica dispensável nos ambientes
containerizados — não é candidato a dockerização (depende de terminal interativo, portas
hardcoded) nem necessário, já que os mesmos dados ficam disponíveis via HTTP/Grafana.

**Logs no Grafana (Loki + Promtail)**: Prometheus só cobre métricas — não indexa texto de
log. Para logs no Grafana, entra o **Loki** (armazenamento/indexação de logs, datasource
nativo do Grafana) alimentado pelo **Promtail** (coleta os logs dos containers Docker,
sem precisar mudar nada no `logger.cpp` — os serviços já escrevem em `stdout` per §3.1).
Decisão já registrada em `Plano_Ingestion.md` ("Grafana unificando PostgreSQL/métricas e
Loki/logs"); aqui fica formalizado que ambos (Loki + Promtail) entram como serviços de
infraestrutura no compose, mesma categoria de Postgres/Prometheus/Grafana — sem exigir
mudança na aplicação.

Stack de observabilidade completo: **Prometheus** (métricas) + **Loki** (logs) +
**Promtail** (coletor) + **Grafana** (visualização unificada).

### Como subir o stack de observabilidade (passo a passo)

O de dev é sempre manual. O de QA sobe sozinho a cada `deploy-qa.yml` (passo "Deploy
observability", que também reinicia o promtail e o Grafana para eles relerem os arquivos do
checkout); o comando abaixo é para quando for preciso à mão. Comandos exatos, copiáveis:

**Dev** (na sua máquina, sob demanda — suba só quando for investigar algo, derrube
depois):
```bash
docker compose -f docker-compose.dev-observability.yml --env-file .env.dev-db up -d
```
- Precisa do `.env.dev-db` (mesmas credenciais do `docker-compose.dev-db.yml`, usadas
  pelo datasource Postgres do Grafana) — se não existir, copie de
  `.env.dev-db.example` e preencha.
- Não precisa do gateway/serviços rodando antes — o Prometheus só começa a mostrar dados
  quando o gateway nativo (`./build/.../service_gateway_http`) estiver de pé, mas o
  `up -d` em si funciona independente disso.
- **Acessar**: Grafana em `http://localhost:3301` (login padrão `admin`/`admin`,
  troca no primeiro acesso), Prometheus em `http://localhost:9091`, Loki em
  `http://localhost:3101` (raramente acessado direto — consulta-se via Grafana).
- **Derrubar quando terminar**: `docker compose -f docker-compose.dev-observability.yml down`
  (usa `down`, não só parar — sem `restart:` configurado, não volta sozinho mesmo
  parado; `down` também limpa a rede/containers do projeto `rdws_dev_obs`).

**QA** (no homelab, fica no ar — precisa do `docker-compose.qa-app.yml` já rodando
antes, pois o Prometheus escrapa o gateway pela rede do Compose):
```bash
docker compose -f docker-compose.qa-observability.yml --env-file .env.qa up -d
```
- Mesmo `.env.qa` já usado pelos outros compose de QA (`docker-compose.qa-app.yml`/
  `qa-db.yml`) — nenhuma variável nova além das que já existem.
- **Acessar** (via Tailscale, mesma máquina do homelab): Grafana em
  `http://fedora-server:3300`, Prometheus em `http://fedora-server:9091`.
- Como tem `restart: unless-stopped`, uma vez no ar fica — não precisa repetir o `up -d`
  a cada deploy do app; só rode de novo se derrubou manualmente ou trocou algo no
  compose (nesse caso `up -d` de novo recria só o que mudou).

**Dica pra quem está começando com Docker**: `docker compose ... up -d` sobe em
background (o `-d`); pra ver se subiu certo, `docker compose -f <arquivo> ps` lista os
containers e o status (`healthy`/`starting`/etc). `docker compose -f <arquivo> logs -f
<serviço>` mostra o log ao vivo de um container específico (ex. `grafana`) se algo não
aparecer no navegador.

**Portainer** (`docker-compose.infra.yml`, container `rdws_portainer`, porta 9000):
✅ dashboard web pra ver containers/volumes/redes/logs do Docker rodando no homelab —
independente de ambiente (dev/qa/prod), por isso em compose próprio (`name: rdws_infra`),
fora do ciclo de vida de qualquer projeto. Não é observabilidade da aplicação (isso é
Prometheus/Loki/Grafana acima) — é debug operacional do próprio Docker.

**RabbitMQ**: já coberto no `Plano_Ingestion.md` (fila do pipeline de ingestão) — entra
no mesmo compose como serviço de infraestrutura (imagem oficial, sem build próprio), com
plugin de management/Prometheus exporter habilitado. Não duplicado aqui; ver aquele
documento para detalhes.

## 3.1 Configuração (`.env`) e logs em container

- **`.env`**: o `Config` (`src/shared/config/config.cpp`) só usa `dotenv::init()` como
  fallback para popular variáveis de ambiente a partir de um arquivo — a leitura real é
  sempre via `std::getenv`. Em container isso significa **não** embutir um arquivo `.env`
  na imagem: as variáveis (`DB_HOST`, `DB_PORT`, `DB_USER`, `DB_PASSWORD`, `DB_NAME`,
  `JWT_SECRET` etc.) são injetadas via `environment:`/`env_file:` no `docker-compose.yml`
  de cada ambiente. Segredos (senha do banco, `JWT_SECRET`) entram via GitHub Secrets nos
  pipelines de deploy, nunca hardcoded na imagem. O `.env.dev` local continua existindo
  só para o fluxo sem Docker.
- **Logs**: o `logger.cpp` já escreve em dois sinks — `stdout` (colorido) e um arquivo
  rotativo `logs/<name>.log` relativo ao cwd. Em container, manter só o sink de `stdout`
  (padrão Docker: `docker logs`, drivers de log, ou Promtail/Loki lendo os logs do
  container) e desabilitar/ignorar o sink de arquivo — evita depender de volume por
  serviço só para não perder logs ao reiniciar o container. Centralização de logs fica
  alinhada com o Grafana já previsto no stack (Loki como fonte adicional, futuramente).

## 3.2 Usuários do gateway (`scripts/rdws_user.sh`)

Ainda não há API de usuários (o `auth_service` só tem `auth.login`): os usuários da tabela `users`
são criados e mantidos com `scripts/rdws_user.sh`, que roda o `psql` dentro do container do
Postgres (`docker exec`). Por padrão aponta para o QA (`rdws_postgres_qa`, `rdws_qa`); em produção,
`DB_CONTAINER=rdws_postgres_prod DB_NAME=rdws_prod`, com `DOCKER_HOST=ssh://...` de fora da VPS.

```bash
scripts/rdws_user.sh list
scripts/rdws_user.sh create <usuário> <email> <admin|operator|viewer>   # pede a senha duas vezes
scripts/rdws_user.sh passwd <usuário>
scripts/rdws_user.sh deactivate <usuário>     # ou activate
```

- A senha nunca vai na linha de comando: é pedida no terminal, ou lida de uma linha do stdin
  (`pass show rdws/qa/deploy | scripts/rdws_user.sh passwd deploy`), e chega ao `psql` pelo stdin.
  Mínimo de 12 caracteres; hash bcrypt do pgcrypto, como o seed da V1 e o login esperam.
- Um usuário desativado não loga mais (o login exige `active = true`); nada é apagado.
- **Em todo ambiente que sai da máquina do desenvolvedor** (QA, produção, máquina de cliente):
  criar um usuário `deploy` (admin) para o sync de rotas do deploy, com a senha nos secrets
  `RDWS_ADMIN_USER`/`RDWS_ADMIN_PASSWORD` do Environment; criar um admin pessoal para cada
  mantenedor; e desativar o `admin` do seed (`admin`/`changeme`, V1). Em produção é um passo do
  primeiro deploy, antes de abrir a porta 3001.
- O seed continua na V1 (migration aplicada) e vale para o banco local de desenvolvimento.

## 3.3 Rotação de segredos

Quando trocar: um segredo vazou (foi parar num commit, num log, num print), alguém com acesso saiu,
ou o ambiente vai para um cliente. Os segredos de cada ambiente moram nos secrets do Environment
do GitHub (`qa`, depois `prod`); o deploy escreve o `.env.<ambiente>` a partir deles e o apaga ao
fim. Trocar o secret não basta para o Postgres e o RabbitMQ: a senha do volume só é lida na
primeira subida, então a troca é feita no servidor e depois no secret. No RabbitMQ isso depende do nome
do nó fixo (§2.3): sem ele, a recriação do container no deploy volta para o `RABBITMQ_DEFAULT_*`.

Regras para todas as receitas:

- O valor novo é gerado no terminal e vai direto para o `gh secret set` pelo stdin; nunca na
  linha de comando (`argv` aparece no `ps` e no histórico), nunca num arquivo versionado.
  `read -rs VAR` lê sem eco quando é preciso digitar.
- Um segredo por vez, com o QA conferido (`/health`, leituras chegando no Grafana) antes do
  próximo.
- Conexões já abertas sobrevivem à troca de senha do Postgres e do RabbitMQ (a senha só é
  checada ao conectar); o deploy logo em seguida reconecta tudo com o valor novo.
- O `rdws_enviro` tem secrets próprios no Environment `qa` do repositório dele: os que são
  cópia dos do `rdws_us` (`RABBITMQ_PASSWORD`, `RDWS_ADMIN_USER`/`RDWS_ADMIN_PASSWORD`) trocam
  junto, e o deploy dele roda depois.

| Segredo | Onde mais vive | Efeito da troca |
|---|---|---|
| `DB_PASSWORD` (role `rdws_user`) | Postgres; datasource do Grafana | nenhum, após o deploy |
| `ENVIRO_DB_PASSWORD` (role `enviro`) | Postgres; secret do `rdws_enviro` | nenhum, após o deploy do `rdws_enviro` |
| `RABBITMQ_PASSWORD` | RabbitMQ; secret do `rdws_enviro` | nenhum, após os dois deploys |
| `RDWS_JWT_SECRET` | só o secret | todo token emitido deixa de valer: todos logam de novo |
| `CREDENTIAL_ENCRYPTION_KEY` | as PSKs em `device_credentials` | nenhum, se as PSKs forem re-cifradas antes (`credential_rekey`) |

**`DB_PASSWORD`**

```bash
openssl rand -base64 33 | tr -d '\n' > /dev/shm/dbpw && chmod 600 /dev/shm/dbpw
# psql dentro do container; \password pede a senha nova duas vezes, sem eco
docker exec -it rdws_postgres_qa psql -U rdws_user -d rdws_qa -c '\password rdws_user'
gh secret set DB_PASSWORD --env qa --repo RDMSE/rdws_us < /dev/shm/dbpw
gh workflow run deploy-qa.yml --repo RDMSE/rdws_us
rm -f /dev/shm/dbpw
```

O `\password` lê do terminal: cole o conteúdo de `/dev/shm/dbpw` (`cat` numa outra aba, ou o
gerenciador de senhas). Ele cifra a senha no cliente, então ela não aparece em log do Postgres.
**Só com `-it` num terminal de verdade:** sem tty (num script, num pipe) ele recebe senha vazia e
*apaga* a senha do role ("empty string is not a valid password, clearing password"), e os
serviços, que conectam por TCP, param de conseguir entrar. Se essa mensagem aparecer, rode de
novo antes de seguir. `ENVIRO_DB_PASSWORD` é a mesma receita com o role `enviro`, o secret no
repositório `RDMSE/rdws_enviro` e o deploy do `rdws_enviro`.

**`RABBITMQ_PASSWORD`**

```bash
openssl rand -base64 33 | tr -d '\n' > /dev/shm/mqpw && chmod 600 /dev/shm/mqpw
# sem a senha no argv, o rabbitmqctl a lê do stdin
docker exec -i rdws_rabbitmq_qa rabbitmqctl change_password rdws_user < /dev/shm/mqpw
gh secret set RABBITMQ_PASSWORD --env qa --repo RDMSE/rdws_us     < /dev/shm/mqpw
gh secret set RABBITMQ_PASSWORD --env qa --repo RDMSE/rdws_enviro < /dev/shm/mqpw
gh workflow run deploy-qa.yml --repo RDMSE/rdws_us     # e depois o do rdws_enviro
rm -f /dev/shm/mqpw
```

**`RDWS_JWT_SECRET`**: `openssl rand -base64 48 | tr -d '\n' | gh secret set RDWS_JWT_SECRET
--env qa --repo RDMSE/rdws_us` e o deploy. As estações e os simuladores não usam JWT (CoAP com
PSK) e não sentem a troca.

**`CREDENTIAL_ENCRYPTION_KEY`** (chave AES-256-GCM das PSKs, 32 bytes). As PSKs guardadas estão
cifradas com a chave atual; trocar só o secret deixa o `device_service` sem conseguir abri-las e
as estações sem DTLS. O `credential_rekey` (mesma imagem, `RDWS_SERVICE=credential_rekey`)
re-cifra todas, inclusive as revogadas, numa transação: abre cada uma com a chave antiga, cifra
com a nova e confere a volta; se uma só não abrir, nada muda e ele diz quais `id` falharam. Sem
`--apply` é ensaio (faz tudo e desfaz). As chaves chegam só pelo ambiente
(`CREDENTIAL_ENCRYPTION_KEY_OLD`/`_NEW`); `docker run -e NOME` sem `=valor` repassa a variável do
shell sem pô-la no `argv`.

```bash
read -rs CREDENTIAL_ENCRYPTION_KEY_OLD   # a chave atual (do gerenciador de senhas)
export CREDENTIAL_ENCRYPTION_KEY_OLD
export CREDENTIAL_ENCRYPTION_KEY_NEW="$(openssl rand -base64 24)"   # 32 caracteres
read -rs DB_PASSWORD; export DB_PASSWORD

rekey() {
  docker run --rm --network rdws_qa_default \
    -e RDWS_SERVICE=credential_rekey -e DB_HOST=postgres -e DB_PORT=5432 \
    -e DB_USER=rdws_user -e DB_NAME=rdws_qa -e DB_PASSWORD \
    -e CREDENTIAL_ENCRYPTION_KEY_OLD -e CREDENTIAL_ENCRYPTION_KEY_NEW \
    ghcr.io/rdmse/rdws_us/services:qa "$@"
}
rekey                                    # ensaio: "the old key opens all N credentials"
docker stop rdws_device_qa               # ninguém cria credencial no meio da troca
rekey --apply                            # código de saída 0 = todas re-cifradas
printf '%s' "$CREDENTIAL_ENCRYPTION_KEY_NEW" | gh secret set CREDENTIAL_ENCRYPTION_KEY --env qa --repo RDMSE/rdws_us
gh workflow run deploy-qa.yml --repo RDMSE/rdws_us   # sobe o device_service com a chave nova
unset CREDENTIAL_ENCRYPTION_KEY_OLD CREDENTIAL_ENCRYPTION_KEY_NEW DB_PASSWORD
```

Se o `--apply` falhar, o banco fica como estava: o `device_service` volta com
`docker start rdws_device_qa` e a chave antiga. Entre o `docker stop` e o fim do deploy as
estações seguem enviando: a ingestão usa as PSKs do cache dela, e um refresh que falha mantém o
cache anterior; só não dá para criar nem revogar credenciais nessa janela. Guarde a chave nova
no gerenciador de senhas antes de fechar o terminal: sem ela as PSKs não abrem mais.

Conferência depois de cada troca: o valor antigo é recusado (`psql` por TCP com a senha antiga,
login AMQP com a antiga, um token antigo dá 401), o `/health` lista todos os serviços e as
leituras da estação e dos simuladores continuam chegando.

## 4. GitHub Actions

- **Runner self-hosted** registrado no homelab (setup manual, fora do escopo do CI em si).
  PRs de fork só rodam depois de aprovados (`all_external_contributors` nas configurações de
  Actions do repositório): o runner tem acesso ao homelab.
Como está em 2026-11-17 (RDWS-205; o desenho original previa um `build.yml` e o deploy de
QA por `pull`, o que voltou a valer):

- **`.github/workflows/ci.yml`**: em push na `main`, em tag `v*` e em PR — build + `ctest`
  no runner self-hosted, checagem dos cabeçalhos SPDX (RDWS-163) e o teste de consumidor
  (RDWS-201), e constrói **uma imagem só para todos os serviços** (o estágio de runtime
  sobre o builder que acabou de passar nos testes; cada container escolhe o binário por
  `RDWS_SERVICE`). Na `main` e em tag, publica essa imagem em
  `ghcr.io/rdmse/rdws_us/services:<sha|qa|latest>`, mais `:vX.Y.Z` numa tag. Antes eram 12
  imagens, uma por serviço: mesmo com a compilação em cache, exportar e publicar as 12 levava
  uns 5 min por merge.
- **`.github/workflows/deploy-qa.yml`**: `workflow_run` depois do CI na `main`, no runner
  self-hosted do homelab. Gera o `.env.qa` dos secrets (com `IMAGE_TAG` = SHA do commit),
  garante o Postgres de QA, roda o Flyway, garante o RabbitMQ, **puxa e sobe** o app
  (`docker-compose.qa-app.yml pull` + `up -d`, sem build), recria os simuladores com a mesma
  imagem (`scripts/qa_simulators.sh`, `RDWS_SERVICE=sensor_simulator_service`), sobe a observabilidade, faz o health check e
  sincroniza o `routes.json` no gateway (`scripts/sync_gateway_routes.py`, RDWS-155). À mão
  (`workflow_dispatch`), o input `image_tag` escolhe a imagem; o padrão `qa` é o último build
  do `main` ou da tag de release.
- **`.github/workflows/deploy-prod.yml`**: `workflow_dispatch` com input `image_tag` —
  reusa a imagem já publicada no GHCR (promoção, não rebuild), fala com a VPS por
  `DOCKER_HOST=ssh://...`, roda o Flyway e o `docker-compose.prod-app.yml up -d`. Ainda não
  rodou de verdade (VPS não provisionada, passo 7 abaixo).
- Migrations do Flyway rodam como step/job dedicado antes do `up -d` dos serviços, em
  ambos os pipelines de deploy.
- **`.github/workflows/migrate-dev.yml`** (2026-07-09): dev continua 100% manual pro
  app/gateway (roda nativo fora do Docker), mas o banco `rdws_dev` é compartilhado
  (fica na homelab) — esse workflow só roda o Flyway a cada push na branch `dev`,
  mantendo o schema sincronizado automaticamente sem precisar de build/CI completo.
  Usa o Environment `development` do GitHub (secrets `DB_USER`/`DB_PASSWORD`/`DB_NAME`),
  que já existia mas ficava sem uso.

## 5. Documentação

Este documento é o registro das decisões tomadas — os três ambientes, como rodar
localmente (sem mudança), como rodar QA/prod via compose, e como funciona o pipeline
de CI/CD — servindo de referência para a implementação e para sessões futuras.

## 6. Ordem de implementação

1. ✅ **Dockerfile do gateway** (`service_gateway_http`) — prova de conceito isolada, valida
   o multi-stage build antes de replicar pros demais serviços.
   - Base `ubuntu:24.04` (não `debian:bookworm`): bookworm só tem `libpqxx-dev` 6.4.5,
     e o código usa API do libpqxx 7 (`pqxx::params`, `exec_prepared`/`exec(prepped,...)`).
   - `src/shared/database/postgresql_database.cpp` faz guard por `PQXX_VERSION_MAJOR/MINOR`
     para compilar sem warnings tanto no 7.8.1 (CI/Ubuntu) quanto em libpqxx ≥7.9 (dev local).
   - Validado: build completo + 134 testes via `ctest` dentro do container, binário do
     estágio `runtime` sobe e responde em `/health`/`/status`.
2. ✅ **docker-compose de QA** orquestrando o gateway (`docker-compose.qa-app.yml` — só o
   gateway por enquanto; demais containers entram nos próximos passos desta lista).
   - `RDWS_AUTH_MODE=jwt` via env (`RDWS_JWT_SECRET` obrigatório, lido de `.env.qa`
     — não versionado; template em `.env.qa.example`).
   - Porta 3001 (HTTP) publicada no host. A 8080 (TCP, registro de backends) fica só na rede do
     Docker (RDWS-272): os serviços, o rdws_enviro e os simuladores usam `gateway:8080`, e o broker
     não autentica quem se conecta nela. No dev ela continua publicada, para os serviços rodados da IDE.
   - `routes.json` persistido em volume nomeado (`gateway_data`), sobrevive a restart.
   - Validado: `docker compose -f docker-compose.qa-app.yml --env-file .env.qa up -d --build`
     sobe o gateway com auth JWT ativo (confirmado no log `auth=jwt`).
3. ✅ **Containers dos serviços** — os 8 de CRUD (`auth`, `farm`, `field`, `device`,
   `device_config`, `sensor`, `sensor_reading`, `persistence`), mais `ingestion_service` e
   `reading_writer_service` depois (passo 5), em
   `docker-compose.qa-app.yml`, reaproveitando o mesmo Dockerfile genérico
   (`--build-arg SERVICE=<nome>`) e bloco `environment` compartilhado via YAML anchor
   (`x-db-env`/`*db-env`) para as credenciais de banco.
   - `Dockerfile` generalizado: agora aceita `--build-arg SERVICE=<target-cmake>`
     (default `service_gateway_http`), localizando o binário por nome em vez de caminho
     fixo (`find build -name "${SERVICE}"`) — a camada de compilação (a mais cara) não
     referencia `SERVICE`, então fica em cache entre builds de serviços diferentes.
   - **Bug real encontrado e corrigido**: `ServiceClient::createConnection` (TCP) usava
     `inet_pton` — só aceita IP literal, não resolve hostname. O `Plano_Deployment.md`
     já afirmava (§2) que nomes de serviço do Compose funcionariam como DNS
     (`tcp://gateway:8080`) sem mudança de código, o que era falso. Trocado por
     `getaddrinfo` (`src/shared/broker/ServiceClient.cpp`), que resolve tanto
     IP quanto hostname. Sem essa correção, nenhum serviço containerizado conseguiria se
     conectar ao gateway via nome DNS do Compose.
   - Validado ponta a ponta: `auth_service` (`docker-compose.qa-app.yml`) conecta no
     gateway via `tcp://gateway:8080`, registra a capability `auth.login`; `POST
     /invoke/auth.login` com o usuário seed (`admin`/`changeme`) retorna JWT; o gateway
     valida esse JWT em `/invoke` (401 sem token, passa com token — mesmo
     `RDWS_JWT_SECRET`/`JWT_SECRET` compartilhado entre os dois serviços).
   - 134/134 testes (`ctest`) continuam passando após a mudança no `ServiceClient`.
   - Validado ponta a ponta com os 8 serviços de uma vez: `GET /status` mostra
     `totalServices: 8, healthyServices: 8` (todas as capabilities registradas); `POST
     /invoke/auth.login` → JWT → `POST /invoke/farm.list` com o token retorna 200 (401
     sem token) — cobre o critério de verificação do §Verificação ("chamada autenticada
     fim-a-fim: login → CRUD num serviço").
4. ✅ **PostgreSQL containerizado** — `rdws_dev` (`docker-compose.dev-db.yml`) e `rdws_qa`
   (`docker-compose.qa-db.yml`) no homelab, imagem `postgis/postgis:16-3.4`.
   `rdws_prod` na VPS fica pra depois (junto do compose de prod).
   - **Refatoração banco/app separados**: banco e app de QA viraram dois arquivos
     (`docker-compose.qa-db.yml` / `docker-compose.qa-app.yml`) em vez de um só, cada um
     com ciclo de vida próprio (redeploy do app não mexe no banco). Os dois usam o mesmo
     `name: rdws_qa` de propósito — isso os coloca no mesmo projeto/rede Compose
     (`rdws_qa_default`) mesmo rodando via comandos `up` separados, então o gateway
     resolve `postgres` por DNS sem precisar declarar rede externa. Validado: `docker
     exec rdws_gateway_qa cat /etc/hosts` mostra a entrada `postgres` resolvida
     corretamente após subir os dois arquivos em sequência.
   - Mesmo padrão vale para prod quando chegar a hora: `docker-compose.prod-db.yml` +
     `docker-compose.prod-app.yml`.
   - Homelab foi reformatado (ambiente limpo) — sem dados a migrar do antigo Postgres
     nativo (`db/init_server.sh` fica obsoleto, mantido só de referência histórica).
   - `rdws_dev` publica a porta 5432 no host (acesso via Tailscale do notebook);
     `rdws_qa` publica 5433→5432 (atualizado em 2026-07-09 — inicialmente sem porta
     publicada, mudou pra permitir inspeção via DBeaver/psql direto via Tailscale; porta
     diferente de 5432 pra não colidir com `rdws_dev` no mesmo host). Serviços do
     próprio compose de QA continuam acessando via DNS interno (`postgres:5432`), a
     porta publicada é só pra acesso externo de ferramentas.
   - Cada compose tem `name:` explícito (`rdws_dev_db` / `rdws_qa`) — **achado
     importante**: sem isso, os dois arquivos compartilhariam o mesmo nome de projeto
     Compose (derivado do diretório) e colidiriam na mesma rede, fazendo um serviço
     `postgres` recriar o do outro arquivo.
   - Migrations via serviço `migrate` (imagem `flyway/flyway:10`, profile `migrate`):
     `docker compose -f docker-compose.<dev-db|qa>.yml --env-file <arquivo> --profile migrate run --rm migrate`.
   - Validado localmente: os dois sobem lado a lado sem conflito, migrations aplicadas
     (schema `flyway_schema_history` em v2, extensões `postgis`/`pgcrypto` ativas),
     `rdws_dev` acessível externamente, `rdws_qa` não.
5. ✅ **RabbitMQ containerizado** — `docker-compose.qa-mq.yml`, subido pelo `deploy-qa`
   antes dos serviços. `IngestionService` e `ReadingWriterService` estão no
   `docker-compose.qa-app.yml` (build local no deploy) e o pipeline roda de ponta a ponta
   em QA com a placa de bancada e os simuladores (2026-10). (Adiado no início porque esses
   serviços ainda não existiam.)
6. ✅ **Prometheus + Loki + Promtail + Grafana containerizados**.
   `docker-compose.qa-observability.yml` + `docker-compose.dev-observability.yml` (ver §3
   para o detalhe da separação por ambiente). `GET /metrics/prometheus` novo no gateway
   (ver §3). Portainer (infra, não observabilidade de app) já estava ✅ desde antes, em
   `docker-compose.infra.yml`.
   - Validado QA: Prometheus raspa `gateway:3001/metrics/prometheus` via DNS interno
     (target `up`, query `rdws_gateway_services_healthy` retorna valor real); Grafana
     provisiona os 2 datasources (`Prometheus`/`Loki`, UIDs fixos) e o dashboard
     (`rdws-gateway-overview`) automaticamente, sem setup manual; Promtail (Docker SD,
     filtrado por `com.docker.compose.project=rdws_qa`) entrega logs no Loki, consultável
     via `{env="qa"}` — inclusive logs dos próprios containers de infra (Grafana).
   - Validado dev: rodando o gateway nativo no host (`./build/.../service_gateway_http`),
     Prometheus alcança via `host.docker.internal:3001` (target `up`); Promtail lê
     `logs/rdws-gateway.log` (montado read-only) e entrega no Loki, consultável via
     `{job="rdws_dev"}` — inclusive os logs JSON estruturados que o `logger.cpp` já
     escrevia, sem precisar mudar nada na aplicação.
7. 🟡 **CI/CD** (GitHub Actions: build → GHCR → deploy-qa → deploy-prod) — por último, pra
   automatizar um fluxo que já foi validado manualmente em cada etapa anterior.
   - ✅ `ci.yml` (build + `ctest` no runner self-hosted) validado com PR real (ver
     `Plano_Gateway_HTTP.md` Fase 10b para o detalhe do bug de submodules corrigido).
   - ✅ `deploy-qa.yml` já existia e funciona (build local no runner self-hosted, sem
     depender do GHCR — homelab builda e sobe direto).
   - ✅ Job `push-ghcr` adicionado ao `ci.yml` (matrix por serviço, publica
     `ghcr.io/rdmse/rdws_us/<service>:<sha|qa|latest>` só em push na `main`, usando
     `GITHUB_TOKEN`, sem secret novo).
   - ✅ `docker-compose.prod-db.yml`/`docker-compose.prod-app.yml` criados (mesmo padrão
     de QA, mas puxando imagem do GHCR via `IMAGE_TAG` em vez de buildar; limites de
     memória por serviço somando ao teto de 1GB da VPS) e `deploy-prod.yml` criado
     (gatilho `workflow_dispatch` com input `image_tag`, `environment: production`,
     roda via `DOCKER_HOST=ssh://...` contra a VPS, sem rebuild — promoção de imagem já
     testada em QA). `.env.prod.example` documenta as variáveis esperadas (versionado só na
     RDWS-273, junto do pipeline IoT e do RabbitMQ em prod, §2.3).
   - ⬜ **Pendente, fora do alcance de automação**: provisionar a VPS (Docker instalado,
     chave SSH autorizada), criar o GitHub Environment `production` com os secrets/vars
     reais (`PROD_SSH_KEY`, `PROD_SSH_USER`, `PROD_HOST`, `DB_PASSWORD`,
     `RDWS_JWT_SECRET` de prod) e disparar o primeiro `workflow_dispatch` de verdade. Logo depois
     do primeiro deploy, criar o `deploy` e os admins pessoais e desativar o `admin` do seed
     (§3.2).
8. **`SensorSimulatorService`** — só depois de tudo dockerizado e rodando em QA e prod
   (etapas 1-7). Fica de fora do compose principal (aplicação separada, ver §1); com o
   pipeline de ingestão já estável, plano próprio detalha seu desenho.
   - QA (2026-10-06): `scripts/qa_simulators.sh`, chamado no fim do `deploy-qa.yml` (ou à
     mão no homelab), constrói a imagem `rdws_us-sensor-simulator:qa` do checkout e recria
     um container por device com `devices.is_simulated = true` (`rdws_sim_device_NN_qa`,
     porta de controle 9100 + id, volume `rdws_qa_sim_data_NN` para o buffer). Remove os
     containers de devices que deixaram de ser simulados. Os containers levam os labels
     `rdws.env=qa`/`rdws.service=sensor_simulator`, que o promtail de QA também coleta.
     Substitui os containers manuais `sim-device-NN` a partir de uma imagem builder
     etiquetada à mão, que nenhum workflow atualizava.
9. **Escalabilidade horizontal do gateway** — backlog, sem data. O `HttpGateway` hoje
   assume instância única (conexões de socket com backends, config/rotas em arquivo local
   por instância); ver `Plano_Gateway_HTTP.md` (Fase 14) para o levantamento completo e o
   plano de migração de `routes.json`/`GatewayConfig` para o banco. Só entra depois de
   todas as etapas acima estarem estáveis em produção.
10. **Habilitar Log volume no Loki** — backlog, sem data. `infra/loki/loki-config.yml`
    não tem `limits_config.volume_enabled: true`; sem isso, o recurso de "Log volume"
    do Explore do Grafana (histograma de volume de logs) mostra aviso de não configurado.
    Não afeta o dashboard principal (`gateway-overview.json`), só o Explore.
11. **Endpoint CoAP público** (§2.2) — quando o primeiro `rdws_weather_node` sair da
    bancada. VPS no tailnet, relay UDP `5685 → fedora-server:5684` para QA, firewall
    (nftables + rate limit); o mesmo para a entrega de firmware (`5691 → fedora-server:5690`).
    `5684/udp` e `5690/udp` já estão publicados no compose de prod (RDWS-273, §2.3). Na bancada o
    device fala direto com o homelab pela LAN, sem depender deste passo.

## Verificação

1. `docker compose -f docker-compose.qa-db.yml up -d && docker compose -f
   docker-compose.qa-app.yml up -d` no homelab e confirmar via `GET /health` do broker
   que todos os serviços se registraram.
2. Confirmar que uma chamada autenticada fim-a-fim (login no `auth_service` → CRUD num
   serviço, ex. `farm_service`) funciona através do broker containerizado.
3. Confirmar que o Flyway aplicou as migrations (`flyway_schema_history` populada) no
   banco correto de cada ambiente (`rdws_dev`/`rdws_qa`/`rdws_prod`) e o
   `seed_fake_data.sql` roda sem erro.
4. Verificar `curl localhost:9091/api/v1/targets` (Prometheus, porta 9091 no host) mostrando todos os alvos "up", e
   o dashboard Grafana carregando dados reais (métricas + logs via Loki).
5. Rodar o workflow `deploy-qa` manualmente uma vez e conferir logs do runner
   self-hosted; só depois habilitar `deploy-prod` contra a VPS.
