# Changelog — rdws_us

Formato baseado em [Keep a Changelog](https://keepachangelog.com/pt-BR/1.1.0/); versões em
[SemVer](https://semver.org/lang/pt-BR/), pela tag git (README, "Versões"). Cada entrada traz a
versão da API e a do schema do banco. Cada linha termina com a issue de origem (`[RDWS-<n>]`,
links no fim do arquivo); as anteriores ao fluxo de issues não têm referência.

## Compatibilidade

| `rdws_us` | API (`apiVersion`) | Schema (Flyway) | `rdws_web` | Estação (`rdws_weather_node`) |
|---|---|---|---|---|
| v0.8.0 | 7 | V29 | `main` de 2026-12-22 (ainda sem versões) | SenML JSON, CoAP Content-Format 110 (`Plano_Telemetria.md`); OTA com MCUboot e `ota` declarado (`Plano_OTA.md`) |
| v0.7.0 | 6 | V28 | `main` de 2026-12-21 (ainda sem versões) | SenML JSON, CoAP Content-Format 110 (`Plano_Telemetria.md`); OTA com MCUboot e `ota` declarado (`Plano_OTA.md`) |
| v0.6.0 | 5 | V27 | `main` de 2026-12-18 (ainda sem versões) | SenML JSON, CoAP Content-Format 110 (`Plano_Telemetria.md`); OTA com MCUboot e `ota` declarado (`Plano_OTA.md`) |
| v0.5.0 | 3 | V24 | — (não iniciado) | SenML JSON, CoAP Content-Format 110 (`Plano_Telemetria.md`); OTA com MCUboot e `ota` declarado (`Plano_OTA.md`) |
| v0.4.2 | 2 | V22 | — (não iniciado) | SenML JSON, CoAP Content-Format 110 (`Plano_Telemetria.md`) |
| v0.4.1 | 2 | V22 | — (não iniciado) | SenML JSON, CoAP Content-Format 110 (`Plano_Telemetria.md`) |
| v0.4.0 | 2 | V22 | — (não iniciado) | SenML JSON, CoAP Content-Format 110 (`Plano_Telemetria.md`) |
| v0.3.0 | 2 | V22 | — (não iniciado) | SenML JSON, CoAP Content-Format 110 (`Plano_Telemetria.md`) |
| v0.2.0 | 2 | V22 | — (não iniciado) | SenML JSON, CoAP Content-Format 110 (`Plano_Telemetria.md`) |
| v0.1.0 | 1 | V16 | — (não iniciado) | SenML JSON, CoAP Content-Format 110 (`Plano_Telemetria.md`) |

## [v0.8.0] — 2026-12-23

O papel de dono da fazenda, que gerencia os membros dela, `apiVersion` 7, e a Fase 13c concluída.
Schema até V29.

**Ao atualizar:**
- A V29 roda no deploy. Ela passa `farm_members.role` para um tipo novo, `farm_role` (`owner`,
  `operator`, `viewer`), e mantém todas as linhas. Ninguém vira dono.
- O `owner` de uma fazenda faz o que o `operator` dela faz e também lista, adiciona, troca e tira os
  operadores e leitores. Só o admin nomeia, troca ou tira um dono, e um dono não mexe na própria linha.
- As rotas de membros passam a aceitar o dono da fazenda, e o `403` delas diz "admin or farm owner role
  required". `access` e o `role` de um membro podem vir como `owner`.
- `GET /users` continua só do admin, então o dono digita o nome de usuário exato.
- Antes de nomear o primeiro dono, leve o `rdws_enviro` para a v0.8.0. Na v0.7.0 ele trata o dono como
  sem acesso aos eventos, alarmes e regras da fazenda.

### Adicionado
- Papel `owner` por fazenda (migration V29, tipo `farm_role`). `GET`, `PUT` e `DELETE
  /farms/{id}/members` aceitam o dono daquela fazenda para operadores e leitores ([RDWS-349]).

### Alterado
- **`apiVersion` 7.** `access` em `GET /farms` e `GET /farms/{id}`, e o `role` dos membros, podem ser
  `owner`. O dono passa em toda checagem de `operator`, e não nas que são só do admin ([RDWS-349]).
- A Fase 13c está concluída: as quatro entregas do `docs/Plano_Acesso_Fazendas.md` estão no QA, com o
  `rdws_enviro` e o console ([RDWS-189]).

## [v0.7.0] — 2026-12-21

Acesso por fazenda (Fase 13c, entregas 1 e 2 do `docs/Plano_Acesso_Fazendas.md`): membros com papel em
cada fazenda e a checagem em tudo o que fica abaixo dela, `apiVersion` 6. Schema até V28.

**Ao atualizar:**
- A V28 roda no deploy e dá a cada usuário que não é admin uma linha em cada fazenda que já existe, com
  o papel que ele tinha: no deploy ninguém perde acesso.
- Daí em diante, quem não é admin vê só as fazendas de que é membro, e o mesmo vale para talhões,
  devices, sensores, leituras, config e diagnóstico. Fora delas, `403`, e as listas vêm sem elas. Uma
  fazenda nova não tem membros até o admin adicioná-los (`PUT /farms/{id}/members/{username}`).
- `users.role` passa a dizer só se o usuário é admin. Em cada fazenda, vale o papel da linha dela.
- O `operator` da fazenda passa a apagar de verdade (`?preview=false`) talhões, devices e sensores, o
  que antes só o admin fazia. Apagar a fazenda continua só com o admin.
- Uma API key não é membro de nada: `403` e listas vazias em tudo o que fica abaixo de uma fazenda. QA e
  produção usam JWT.
- Até a entrega 3 do plano, no `rdws_enviro`, as rotas do enviro (eventos, alarmes, regras) continuam
  respondendo para todas as fazendas.

### Adicionado
- Membros por fazenda (`farm_members`, migration V28), com papel `operator` ou `viewer`:
  `GET /farms/{id}/members`, `PUT` e `DELETE /farms/{id}/members/{username}`, só para o admin.
  `GET /users` (admin) lista nome, papel e se está ativo, sem email nem id. `GET /farms` e
  `GET /farms/{id}` trazem `access`, o papel de quem pediu naquela fazenda ([RDWS-342]).
- Um teste percorre o `routes.json` e falha se uma rota não estiver classificada como pública, só
  admin ou de fazenda, para nenhuma rota nova entrar sem a checagem ([RDWS-344]).

### Alterado
- **`apiVersion` 6.** Cada usuário que não é admin vê e muda só o que está nas suas fazendas: fazendas,
  talhões, devices, sensores, leituras, config e diagnóstico do device. O `viewer` lê; o `operator`
  também edita a fazenda e cria, edita e apaga talhões, devices e sensores dela, e muda a config dos
  devices. Criar e apagar fazendas, os membros, as credenciais dos devices e o firmware continuam só com
  o admin ([RDWS-342], [RDWS-344]).
- A prévia do delete (sem `?preview=false`) passa a exigir acesso à fazenda ([RDWS-342], [RDWS-344]).

## [v0.6.0] — 2026-12-18

O que o console web precisava (nome e último contato dos devices, config da estação com detecção de
conflito, leituras por período, contornos de fazendas e campos, posição do device), `apiVersion` 5, a
rotação dos segredos de infraestrutura e a correção de um serviço que podia abortar com requisições em
paralelo. Schema até V27.

**Ao atualizar:**
- Quem lê ou grava campos (`/fields`) passa a usar `area_ha` no lugar de `area`.
- Quem grava a config da estação manda o UUID do sensor em `onboard[].sensor_id`; o número interno dá
  `400`.
- Passam a dar `400`: a área mandada como texto, um `type` ou `status` que não existe e um `status` vazio.
- Quem lê o `/health` encontra `uptimeSec` no lugar de `uptimeEpochSec`.
- O nó do RabbitMQ passa a ter nome fixo. Num ambiente que já existe, o primeiro deploy começa com a pasta
  de dados vazia: esvazie as filas antes e recrie depois os usuários e as policies feitos à mão. No QA
  isso já foi feito.
- As migrations V25 a V27 rodam no deploy.

### Alterado
- **`apiVersion` 5.** A área do campo passa a se chamar `area_ha`, para dizer a unidade (hectares), nas
  respostas e no corpo de `POST` e `PUT /fields`. O nome antigo, `area`, dá `400` ([RDWS-332]).
- **`apiVersion` 4.** `GET` e `PATCH /devices/{id}/config` usam o UUID do sensor em
  `onboard[].sensor_id`, e não mais o número interno, que passa a dar `400`. O que está gravado e o
  que a estação recebe não mudam ([RDWS-322]).

### Adicionado
- `POST` e `PUT /devices` aceitam a posição em `location` (`lat` e `lng`), que antes só o próprio device
  mudava. Ela vale até ser apagada com `null`, mesmo que o device mande coordenadas. Os `GET` trazem
  `location_source` (`manual`, `device` ou `null`). Migration V27 ([RDWS-336]).
- A fazenda ganha contorno e área, com as mesmas regras do campo, e os dois aceitam um contorno em
  várias partes (`MultiPolygon` GeoJSON). Partes que se sobrepõem ou dividem uma borda dão `400`.
  Migration V26 ([RDWS-334]).
- `POST` e `PUT /fields` aceitam o contorno do campo em `geometry` (`Polygon` GeoJSON) e calculam a
  área dele. Sem contorno, o `PUT` passa a aceitar a área, que antes só entrava na criação
  ([RDWS-330]).
- `GET /sensors/{id}/readings` aceita `bucket` (`5m`, `15m`, `1h` ou `6h`) e devolve média, mínimo,
  máximo e contagem por período, sem as leituras fora da faixa. Um intervalo com mais de 10000
  períodos recebe `400`, em vez de uma resposta cortada ([RDWS-327]).
- `PATCH /devices/{id}/config` aceita a `version` que o cliente leu: se a config mudou desde então,
  responde `409` com a versão atual e não grava nada. Sem ela, funciona como antes. O sucesso passa
  a devolver a versão em `data.version` ([RDWS-323]).
- O gateway repassa o campo `details` dos erros dos serviços, que antes se perdia: no `409` acima,
  `details.version` é a versão atual ([RDWS-323]).
- Devices ganham um `name` opcional, de até 100 caracteres, que pode repetir: aceito em `POST` e
  `PUT /devices` (no `PUT`, omitir mantém e `null` apaga) e devolvido nos `GET`. O Farm Overview e os
  alertas de frota mostram "Nome #12", ou o tipo quando não há nome. Migration V25 ([RDWS-316]).
- `GET /devices` e `GET /devices/{id}` trazem `last_seen`, `expected_interval_s` e `silent`, com a
  mesma regra do alerta de estação silenciosa (view `device_liveness`) ([RDWS-310]).
- `GET /devices` e `GET /devices/{id}` trazem `has_active_key`: `false` se a chave do device foi
  revogada, ou se ele nunca teve uma, o que antes só aparecia como `404` ao tentar girá-la
  ([RDWS-320]).
- `schemas/*.json`: os schemas dos pedidos e da config da `weather_station`, gerados do código pelo
  `export_schemas`, para outros clientes reusarem a validação. Um teste falha se os arquivos ficarem
  desatualizados ([RDWS-311]).

### Segurança
- `scripts/rdws_user.sh` cria usuários do gateway, troca senha e ativa ou desativa, sem API e sem
  a senha na linha de comando (pedida no terminal ou lida do stdin). No QA, o sync de rotas do
  deploy passa a logar com um usuário `deploy` próprio, e o `admin`/`changeme` do seed (V1) fica
  desativado. O `.env.qa.example` não traz mais valores de segredo, e a senha do admin de QA saiu
  da coleção do Bruno (`adminPass` é segredo local) ([RDWS-187]).
- `credential_rekey` (na mesma imagem, `RDWS_SERVICE=credential_rekey`) re-cifra todas as PSKs de
  `device_credentials` de uma `CREDENTIAL_ENCRYPTION_KEY` para outra numa transação, tudo ou nada,
  com ensaio por padrão e `--apply` para gravar; as chaves vêm só do ambiente. Runbook de rotação
  dos segredos de infraestrutura (banco, RabbitMQ, JWT, chave das PSKs) no `Plano_Deployment.md`,
  §3.3 ([RDWS-298]).
- A senha do banco não vai mais na linha de comando: o Flyway dos composes de banco (dev, QA,
  produção) a recebe em `FLYWAY_PASSWORD`, e o `scripts/qa_simulators.sh` a repassa com
  `docker run -e DB_PASSWORD`, sem o valor; antes ela aparecia no `ps` do servidor durante o
  deploy ([RDWS-298]).
- `POST /auth/login`: depois de 5 senhas erradas seguidas para o mesmo usuário, exista ele ou não, o
  login responde `429` por 1 minuto, mesmo com a senha certa. A contagem fica na memória do
  `auth_service` e zera com um login correto ([RDWS-308]).

### Corrigido
- Um serviço podia abortar se uma requisição terminasse no momento exato em que o `ServiceClient`
  limpava as já concluídas. Aparecia com muitas requisições em paralelo ([RDWS-338]).
- O gateway aceita os nomes dos cabeçalhos HTTP em qualquer caixa: `authorization` em minúsculas, como
  alguns clientes e proxies mandam, dava `401` com um token válido ([RDWS-326]).
- Números inteiros em `area` (`POST /fields`) e em `location` (`POST` e `PUT /farms`) eram descartados
  sem erro: `"area": 12` respondia com sucesso e gravava o campo sem área. Valores que não cabem no banco dão
  `400` com o campo, em vez de `500`: nome de fazenda e de campo acima de 255 caracteres, unidade de
  sensor acima de 32, `area` fora de 0 a 99.999.999. `location` exige `lat` e `lng`, dentro dos limites
  do mapa. `area` como texto, que antes era aceita, também dá `400` ([RDWS-318]).
- Device ou sensor com `type` ou `status` que não existe: a API responde `400` com o campo, em vez de
  `500`. Os valores aceitos passam a constar dos schemas. Criar um device com `status` vazio, que
  antes virava `active`, também dá `400`; basta omitir o campo ([RDWS-314]).
- Config do gateway (`/config/...`): uma mudança que não pode ser gravada no arquivo de config é
  desfeita e responde 500 (antes a falha era ignorada e a mudança se perdia no restart). O arquivo
  é gravado num temporário e renomeado, então um crash no meio não o deixa truncado. O
  `PATCH /config/capabilities/{cap}` passa a manter os campos que o corpo não traz (antes, sem
  `timeoutMs`, o timeout configurado era zerado) ([RDWS-303]).
- Um só `RAPIDJSON_ASSERT` em todo o código: o do valijson, que lança exceção, entra antes do
  RapidJSON em toda unidade de compilação (`src/third_party/rapidjson_prelude.h`). Antes cada
  unidade ficava com um ou outro conforme a ordem dos `#include` (as mesmas funções do RapidJSON
  compiladas de dois jeitos no mesmo binário). Em Release, um uso errado do RapidJSON vira exceção
  tratada em vez de comportamento indefinido; o build não tem mais avisos no nosso código
  ([RDWS-303]).
- `/health`: o campo `uptimeEpochSec` vira `uptimeSec` e passa a contar desde o `start()` do
  gateway; antes era o `steady_clock` cru, que no Linux conta desde o boot da máquina e não zerava
  quando o gateway era recriado ([RDWS-302]).
- RabbitMQ de QA e de produção com o nome do nó fixo (`hostname: rabbitmq`): um container recriado
  pelo deploy começava numa pasta vazia do volume, sem os usuários criados à mão, as policies e as
  mensagens que ainda estavam na fila ([RDWS-300]).

### Observabilidade
- Leituras descartadas como duplicata (mesmo sensor e timestamp, `ON CONFLICT DO NOTHING`) passam
  a ser contadas: `duplicates=N` na linha "queues drained" do `reading_writer_service` e o painel
  "Duplicate readings" na linha Fleet Health do Farm Overview. Uma estação reenviando lotes, como
  na regressão da RDWS-157, aparece no mesmo dia ([RDWS-304]).

## [v0.5.0] — 2026-12-11

Atualização de firmware pela rede (OTA), `apiVersion` 3 (deletes em cascata com prévia), as
correções de segurança da revisão externa, o pipeline IoT no compose de produção e uma rodada de
correções de concorrência no broker e no cliente dos serviços. Schema até V24.

**Ao atualizar:**
- Um cliente que apaga fazenda, campo, device ou sensor com `DELETE` simples precisa acrescentar
  `?preview=false`; sem ele, o delete só mostra o que iria junto.
- Um cliente que lê janelas de leituras com mais de 1000 leituras precisa passar `limit`.
- A porta 8080 (registro de serviços do broker) não é mais publicada no host: nada no host pode
  usá-la, só a rede do Docker.
- O deploy precisa do `firmware_service`, com `5690/udp` e o volume `firmware_images` (já no compose
  de QA e no de produção).
- As migrations V23 e V24 rodam no deploy.

### Observabilidade
- "Ingestion delay" (Farm Overview) passa a mostrar o atraso real, a idade da leitura mais nova de
  cada ciclo de envio, em vez do intervalo de envio; o painel novo **"Uplink backlog"** mostra o
  quanto a estação ficou para trás além do intervalo esperado ([RDWS-236]).
- Farm Overview, linha Device Health: a tabela **"Firmware (OTA)"** mostra, por device, o build que
  roda, o alvo, se o OTA está habilitado, a rejeição atual e o estado da atualização, com as mesmas
  regras de `GET /devices/{id}/firmware-status` (`none`, `pending`, `downloading`, `applied`,
  `rejected`, `disabled`). A tabela **"Firmware rejections"** lista as imagens que cada estação
  rejeitou no período, com a causa (`sha`, `boot`, `crash`, `twice`) ([RDWS-265]).

### Firmware (OTA)
- Registro de imagens de firmware e alvo por device, base da atualização pela rede
  (`docs/Plano_OTA.md`): leitor de imagens do MCUboot, schema **V23** (`firmware_images`,
  `device_firmware`, `device_firmware_targets`) e o serviço novo **`firmware_service`**, com as rotas
  `/firmware-images`, `/devices/{id}/firmware-target`, `/devices/{id}/firmware-ota` e
  `/devices/{id}/firmware-status`, só para admin. Nada é entregue às estações ainda ([RDWS-241]).
- Entrega da imagem por CoAP/DTLS: `GET /fw` em blocos, na porta **5690/udp** do `firmware_service`, com a
  PSK do device, que só recebe o seu próprio alvo. No máximo 4 downloads ao mesmo tempo
  (`FIRMWARE_MAX_DOWNLOADS`). Nenhuma estação pede ainda ([RDWS-244]).
- Oferta de firmware no `2.04`: a estação que declara `ota` recebe `{"fw": {build, size, sha256, class,
  port, try}}` quando deve baixar uma imagem. Quem decide é o `firmware_service` (capability interna
  `firmware.offer`); a config pendente vai antes, e a oferta no ciclo seguinte. Nenhum firmware declara
  `ota` ainda ([RDWS-248]).
- Rollout em ondas: uma imagem, uma lista ordenada de ondas de devices, a primeira sendo o canário.
  Schema **V24** (`firmware_rollouts`, `firmware_rollout_waves`, `firmware_rollout_devices`) e as
  rotas `/firmware-rollouts` (criar, listar, ler, `release`, `stop`), só para admin. Cada onda sai só
  pelo `release` do admin, e só depois de todo device das ondas já liberadas rodar a imagem pelo soak
  (`soakSeconds`, 24 h por padrão); liberar define o alvo e não habilita o OTA. O rollout para sozinho
  quando um device rejeita a imagem. O início do soak vem do `device_service`, pela capability interna
  nova `device.firmware_since` ([RDWS-278]).

### Segurança
- O gateway recusa com `400` um body que traga um dos campos que ele mesmo injeta no evento
  (`capability`, `lambdaContext`, `identity`, `pathParameters` e os demais do evento), nas rotas
  `/invoke/{capability}` e REST. Antes, o campo do body era o que os serviços liam: com qualquer
  token válido, dava para escolher outra capability do serviço roteado (inclusive as que devolvem
  PSKs), passar por admin ou trocar o id da URL ([RDWS-268]).
- A porta **8080** (registro de serviços do broker) não é mais publicada no host no QA nem na
  produção: fica só na rede do Docker, onde os serviços, o `rdws_enviro` e os simuladores já a usavam
  (`gateway:8080`). Antes, qualquer máquina da rede local podia se registrar como serviço ou chamar
  qualquer capability sem token. O broker também passa a aceitar a resposta de um request só da
  conexão para onde ele foi enviado ([RDWS-272]).

### API
- **`apiVersion` 3.** Os deletes de fazenda, campo, device e sensor apagam em cascata, e agora **só
  apagam com `?preview=false`**. Sem o parâmetro (ou com `true`), respondem `200` com o que iria
  junto (`counts`: campos, devices, sensores, leituras, telemetria) e não mudam nada. O delete real
  passa a exigir admin e vai para o log com quem pediu e as contagens. Um cliente que apagava com
  `DELETE` simples precisa acrescentar `?preview=false` ([RDWS-251]).
- `GET /sensors/{id}/readings` aceita `limit` (padrão 1000, máximo 10000; outro valor recebe
  `400`), que agora vale também com `from` e/ou `to`. Antes, uma janela de tempo não tinha limite e
  vinha inteira; agora vêm as `limit` leituras mais recentes dela. Um cliente que lia janelas com
  mais de 1000 leituras precisa pedir um `limit` maior ou dividir a janela ([RDWS-259]).

### Plataforma
- O compose de produção passa a ter o pipeline IoT: `ingestion_service` (`5684/udp`),
  `reading_writer_service` e `firmware_service` (`5690/udp`), mais o RabbitMQ num compose próprio
  (`docker-compose.prod-mq.yml`, sem porta publicada), que o `deploy-prod.yml` sobe antes do app.
  Sem eles, nenhuma estação mandava leituras nem atualizava firmware em produção. O
  `.env.prod.example`, citado pelos composes mas nunca versionado, agora existe ([RDWS-273]).
- O limite de requests simultâneos por capability da config do gateway (`maxConcurrentRequests`)
  passa a valer: acima dele, o gateway responde `503` na hora, com o motivo, sem enviar ao serviço.
  Antes o campo era aceito e gravado pela API de config, mas não tinha efeito. `0`, o padrão, segue
  sem limite ([RDWS-274]).
- O build não aplica mais `-fpermissive`, `-Wno-error=narrowing` e `-Wno-error=class-memaccess` a
  todo o código: eram um contorno para o RapidJSON 1.1.0 no GCC 14, e o GCC 13 do builder (Ubuntu
  24.04) compila tudo sem eles ([RDWS-275]).

### Corrigido
- Um POST, PUT, PATCH ou DELETE sem `Content-Length` (e sem `Transfer-Encoding`) é respondido na
  hora, com corpo vazio, como manda a RFC 9112. Antes o gateway HTTP esperava o corpo até o timeout
  de leitura, e um `curl -XPOST` sem `-d` levava 5 s ([RDWS-283]).
- O cliente dos serviços não fecha mais o socket do broker enquanto a thread que lê dele ainda
  pode usá-lo: ao parar o serviço, ou ao derrubar uma conexão muda (sem PONG), ele só interrompe a
  conexão, e o fd é fechado depois que a leitura terminou. Antes, a leitura podia cair num socket
  novo que recebeu o número do fd fechado. É a mesma correção feita no broker ([RDWS-290]).
- O broker espera as threads que leem cada conexão ao parar: elas rodavam soltas e podiam usar o
  gateway já destruído, ou ler de um socket novo que recebeu o número de um fd fechado. Ao parar, o
  broker derruba as conexões, espera as threads e só então fecha os fds; a thread de uma conexão que
  terminou sozinha é recolhida na conexão seguinte ([RDWS-271]).
- O broker não mistura mais mensagens enviadas ao mesmo serviço ao mesmo tempo: várias threads
  escreviam no mesmo socket sem trava, e uma mensagem grande (uma lista de leituras) podia chegar
  intercalada com outra e quebrar as duas. Cada conexão agora escreve uma mensagem inteira por vez, e
  uma escrita interrompida no meio continua de onde parou em vez de perder o resto, no broker e no
  cliente dos serviços. Uma conexão fechada não recebe mais escrita, nem é fechada duas vezes ([RDWS-270]).
- O broker não trava mais ao tirar do registro um serviço que parou de mandar heartbeat (60 s sem
  PING com o socket ainda aberto), nem quando um serviço se registra de novo com o mesmo id antes de
  a conexão antiga cair. Nos dois casos o registro de serviços pegava a própria trava duas vezes e
  parava para sempre, e com ele o roteamento de todas as chamadas ([RDWS-269]).
- `GET /sensors/{id}/readings` só com `to` ignorava o `to` e devolvia as 1000 leituras mais
  recentes; agora devolve as leituras até ele ([RDWS-259]).
- Os serviços não caem mais quando o Postgres sobe depois deles (o Docker do host reiniciando, por
  exemplo): a conexão com o banco não é mais exigida na construção, e abre no primeiro uso. Antes,
  seis serviços abortavam e o Docker os reiniciava; agora respondem erro até o banco voltar. O
  simulador espera o banco na subida ([RDWS-252]).
- Requests simultâneos ao mesmo serviço não dividem mais a conexão com o banco: cada serviço de
  API (device, device_config, farm, field, sensor, sensor_reading e firmware) atende um request por
  vez, inteiro, o que impede que dois requests se misturem numa transação. Cada serviço atende no
  máximo o seu `maxConcurrent` de requests ao mesmo tempo; o excedente recebe `503` na hora, sem
  fila. A carga informada no ping, que era sempre zero, passa a contar os requests em andamento, e o
  gateway não tira mais do roteamento um serviço que estava cheio no último ping ([RDWS-258]).
- Ingestão: durante um handshake, a `libcoap` podia ler a PSK de um cache que o refresh periódico
  acabara de apagar (janela de microssegundos, sem ocorrência conhecida), e uma credencial com hex
  inválido derrubava o processo. O cache virou a classe compartilhada `rdws::coap::PskCache`, com um
  conteúdo imutável por carga; uma credencial inválida é ignorada e registrada no log ([RDWS-244]).

## [v0.4.2] — 2026-11-24

Os alertas de frota passam a chegar por Telegram. Sem mudança de API nem de schema.

**Ao atualizar:** o Grafana passa a exigir `TELEGRAM_BOT_TOKEN` e `TELEGRAM_CHAT_ID` no ambiente e
não sobe sem eles ("could not find Bot Token"). No QA vêm do `.env.qa` (secrets do GitHub); no
dev há um valor padrão; um compose novo (produção) precisa defini-los.

### Observabilidade
- Os alertas de frota ("Silent station", "Restart loop") passam a notificar por **Telegram**: um
  contact point provisionado por arquivo, com token e chat vindos do ambiente do Grafana
  (`TELEGRAM_BOT_TOKEN`, `TELEGRAM_CHAT_ID`), e cada regra apontando para ele, sem mexer na árvore
  de notificação. Antes caíam na política raiz, cujo receiver é `empty`, e não chegavam a ninguém.
  As duas regras só consideram devices `active`: um device aposentado (`inactive`) seria
  notificado para sempre, e um em `maintenance` está parado de propósito ([RDWS-231]).

## [v0.4.1] — 2026-11-20

Correções e infraestrutura, sem mudança de API nem de schema: a ingestão descarta registros com
instante impossível, o build não depende mais dos servidores centrais do Ubuntu, o mapa do Farm
Overview volta a ter fundo e o Grafana fica numa versão fixa.

### Documentação
- `Plano_Indices_Derivados.md` e `Plano_Alerting.md` ficam só com o que é da plataforma: a
  config de cada leitura (D1.1), a altitude do device e o fuso da fazenda (D7), os triggers do
  device (Camada 1), a plausibilidade e a cópia das leituras pela fanout. O cálculo dos índices
  e a avaliação de alarmes saem deste repositório, com as seções correspondentes do
  `Backlog.md` (separação open-core, passo 5) ([RDWS-221]).

### Plataforma
- O `Dockerfile` instala os pacotes do Ubuntu de um mirror do país (`ARG UBUNTU_MIRROR`, padrão
  `http://at.archive.ubuntu.com/ubuntu`, também para o `-security`) nos dois estágios: em
  2026-11-19 o `archive.ubuntu.com` e o `security.ubuntu.com` ficaram horas inacessíveis daqui,
  e um build sem as camadas do apt em cache teria falhado. Muda com `--build-arg` ([RDWS-224]).

### Observabilidade
- O mapa do Farm Overview volta a ter fundo: a camada "default" dos mapas do Grafana passa a ser
  o OpenStreetMap (`GF_GEOMAP_DEFAULT_BASELAYER_CONFIG`, nos compose de dev e de QA), que não
  pede chave; o padrão do Grafana (CARTO) passou a pedir uma. Vale para todo mapa novo, e o
  painel não muda. O Grafana fica fixo na versão 13.1.0 (era `latest`): atualizar passa a ser
  uma mudança deliberada ([RDWS-223]).

### Ingestão
- Registros com instante impossível, antes de 2020-01-01 ou mais de 1 h à frente do relógio do
  servidor, são descartados: leituras e diagnósticos, contados em `invalid_time` na linha de log
  do pack, que continua sendo confirmado. Pega o RTC em 2000-01-01 depois de um reset e o
  contador desde o boot lido como tempo relativo (`Plano_Telemetria.md`) ([RDWS-225]).
## [v0.4.0] — 2026-11-17

As leituras passam pela exchange fanout `rdws.sensor_readings` (passo 3 da separação open-core),
e o `rdws_us` passa a ser incluível como dependência sem chave SSH: o que o repositório privado
`rdws_enviro` (passo 4) precisa. Sem mudança de API nem de schema.

### Plataforma
- Os submódulos (inih, valijson, dotenv-cpp) passam a ser clonados por HTTPS: um projeto que
  inclui o `rdws_us` (por `FetchContent` ou submódulo) não precisa mais de chave SSH no GitHub
  ([RDWS-219]).

### Ingestão
- As leituras passam por uma exchange fanout (`rdws.sensor_readings`): cada consumidor recebe a
  própria cópia, numa fila sua. O writer continua na fila `sensor_readings`; a ingestion
  declara essa fila e a ligação, para nenhuma leitura se perder se ela subir antes do writer.
  Prepara o `AlertingService` do repositório privado ([RDWS-216]).

## [v0.3.0] — 2026-11-17

Ponto estável antes do passo 3 da separação open-core (a exchange fanout, que mexe no caminho de
escrita das leituras). Sem mudança de API nem de schema. O client do broker vira biblioteca
própria e ganha a detecção de conexão meio-aberta; o CI e o deploy de QA passam a usar uma imagem
só, e do merge ao QA atualizado caiu de ~21 para ~4 min.

### Plataforma
- O client do broker detecta uma conexão meio-aberta (gateway travado, ou a rede caiu sem
  fechar a conexão): sem nenhuma mensagem do broker por 75 s, desconecta e o laço de reconexão
  assume. Antes, o `recv()` ficava bloqueado para sempre e o serviço parecia no ar sem receber
  nada ([RDWS-212]).
- O client do broker (`ServiceClient`, `ServiceIdentity`) virou a biblioteca `rdws_broker_client`
  em `src/shared/broker/`, Apache-2.0 como o resto de `src/shared`. Os serviços a linkam no lugar
  do gateway inteiro (só o `auth_service` ainda usa o gateway, para assinar o JWT). Outro projeto
  pode incluir o `rdws_us` e compilar só as bibliotecas compartilhadas (`RDWS_SHARED_ONLY`),
  testado no CI por `tests/consumer/` ([RDWS-201]).
- `.dockerignore` tira do contexto do build o que não é código (docs, Bruno, infra, CI, os
  `.env` gerados pelos deploys): o deploy de QA reaproveita a compilação do CI e um commit só de
  docs não recompila nada ([RDWS-205]).
- **Uma imagem só para todos os serviços** (`ghcr.io/rdmse/rdws_us/services`): o estágio de
  runtime leva os binários que o builder compilou e testou, e cada container escolhe o dele
  por `RDWS_SERVICE`. O CI a constrói e publica uma vez; o deploy de QA a puxa pelo SHA do
  commit em vez de construir. Saem os 12 pacotes por serviço no GHCR e o job `push-ghcr`.
  Do merge ao QA atualizado: de ~21 min para ~7 min ([RDWS-205]).
- A versão da solução vai para a imagem como variável de ambiente (`RDWS_VERSION`, lida por
  `rdws::version()`), e não mais compilada: o CI do merge reaproveita a compilação do PR em vez
  de compilar tudo de novo, porque a versão muda a cada commit ([RDWS-210]).

### Ingestão
- No QA, a ingestion se registra no gateway com o ambiente `qa` (antes, `test`: faltava o
  `RDWS_ENVIRONMENT` no `docker-compose.qa-app.yml`) ([RDWS-203]).
- Quando a primeira carga dos caches (credenciais, donos dos sensores) falha, por exemplo porque
  a ingestion subiu antes do `device_service` num deploy, ela tenta de novo a cada 5 s, e não
  só no ciclo de 60 s. Antes, nesse minuto todo handshake DTLS era recusado ([RDWS-199]).

## [v0.2.0] — 2026-11-13

A API passa a endereçar farms, fields, devices e sensors pelo `public_id` (UUID), Fase 13a do
`Plano_Gateway_HTTP.md`: quebra o contrato, por isso `apiVersion` 2. Os ids internos seguem no
banco, no Grafana e no protocolo da estação.

### Configuração da estação
- `GET /devices/{id}/config/status`: se a versão atual roda na estação (`applied`, `pending`,
  `rejected` ou `unknown`), a partir do último `cfg_version`/`cfg_rej` que ela declarou
  ([RDWS-180]).
- `GET /devices/{id}/diagnostics`: o snapshot de diagnóstico mais recente do device. O
  `device_service` é o dono da leitura de `device_telemetry`; o `device_config_service` a
  consulta pelo gateway (`DeviceDiagnosticsClient`), não pela tabela ([RDWS-180]).

- `farms.timezone` (fuso IANA, padrão `America/Sao_Paulo`, validado contra o
  `pg_timezone_names`) e `devices.elevation_m`/`elevation_source` (altitude informada pela API
  como `manual`), para os índices derivados ([RDWS-182]).

### Plataforma
- `JsonObj` grava `null` (`setNull`, `setOrNull`) ([RDWS-180]).
- `db/seeds/seed_fake_data.sql` preenche as cópias do `public_id` do pai, obrigatórias desde a
  V19 ([RDWS-28]).

### Segurança
- Farms, fields, devices e sensors endereçados pelo `public_id` (UUID) em vez do id sequencial,
  que permitia enumerar todos: o `id` nas respostas e nos paths (`/farms/{id}`, `/fields/{id}`,
  `/devices/{id}`, inclusive `diagnostics` e `credential/rotate|revoke`, `/sensors/{id}`) e as
  referências ao pai (`farm_id` dos fields, `field_id` dos devices, `device_id` dos sensors:
  corpo, filtro e resposta) agora são UUIDs, e um
  id numérico responde `400`. `PUT` e `DELETE` de um recurso inexistente respondem `404` (antes,
  sucesso). O filho guarda o `public_id` do pai (`fields.farm_public_id`,
  `devices.field_public_id`, `device_configurations.device_public_id`,
  `sensors.device_public_id`, FK composta com o id interno), para nenhum serviço ler a tabela de
  outro. `POST /sensors` passa a responder `404` para um device inexistente (antes, a FK falhava
  com `500`). `/devices/{id}/config` e
  `/devices/{id}/config/status` também recebem o UUID, e o `deviceId` da config passa a ser ele
  (o `id` da linha de config, interno, saiu da resposta). A estação não muda: o protocolo CoAP
  continua com os ids internos (`bn` do SenML, `sensor_id` da config); a ingestion pede a config
  pelo UUID que o cache de credenciais agora traz. Exceção: o `onboard[].sensor_id` da config
  continua o id interno do sensor, porque é o do protocolo da estação (backlog).
  `/sensors/{id}/readings` recebe o UUID do sensor (desconhecido: `404`, não lista vazia), o
  `sensor_id` das leituras vem em UUID, e `/sensors/{id}/readings/{rid}` só acha uma leitura
  daquele sensor: antes, qualquer `rid` aparecia sob qualquer sensor. O `id` da leitura continua
  o sequencial, alcançável só sob o próprio sensor. `apiVersion` passa a `2` ([RDWS-28]).
- `POST /invoke/{capability}` só encaminha capabilities expostas por uma regra de rota; antes,
  qualquer token válido chamava capabilities só de serviço, como as que devolvem as chaves PSK
  ativas (`device_credential.get_active`/`list_active`). Essas duas também recusam (`403`) uma
  requisição com identidade de cliente HTTP ([RDWS-188]).

### Corrigido
- Gateway: quando o serviço respondia antes de o handler HTTP começar a esperar, o pedido era
  descartado como se fosse interno e o cliente recebia `404 Request not found` de uma
  requisição bem-sucedida. Agora só os pedidos internos marcados como fire-and-forget (as
  pontes de persistência) são descartados na resposta ([RDWS-184]).

## [v0.1.0] — 2026-11-10

Primeira versão marcada. Registra o estado da solução antes da separação open-core (o que
fica no repositório privado está em `docs/Backlog.md` e na memória do plano).

### Plataforma
- Gateway HTTP com service broker (TCP/UNIX), roteamento por capability, validação de input por
  schema e autenticação JWT.
- Role `admin` nos endpoints administrativos do gateway (`/routes`, `/config`, `POST /events`)
  ([RDWS-155]).
- Microserviços: auth, farm, field, device (inclui as credenciais PSK: rotação e revogação),
  device_config, sensor, sensor_reading e persistence; simulador de estações para o QA.
- Versão da solução e da API em `GET /status`, nos serviços e nas imagens ([RDWS-178]).

### Ingestão
- `IngestionService` (CoAP/DTLS-PSK, identidade pelo handshake), só SenML JSON: o JSON legado
  responde `4.15` ([RDWS-165]).
- Publisher confirms em lote no RabbitMQ; `5.03` quando o pack não foi aceito, e a estação
  reenvia ([RDWS-157]); o simulador envia em packs de até 200 leituras ([RDWS-161]).
- Faixas plausíveis por unidade: leitura fora da faixa gravada com o flag `out_of_range`
  (`0x4000`) ([RDWS-174]).
- `ReadingWriterService` resiliente a banco e RabbitMQ fora (SQLSTATE, reconexão,
  dead-letter `.dead`, prefetch 100) ([RDWS-157]).
- `rec_cfg` → `device_config_spans` (versão da config de cada leitura) ([RDWS-167],
  [RDWS-169]); `lat`/`lon` → `devices.location` ([RDWS-165]).

### Configuração da estação
- Config versionada pelo banco, entregue na resposta CoAP (piggyback), com histórico
  (`device_config_history`, [RDWS-153]).
- `triggers[]` (edge triggers) validados no backend e convertidos para o ponto fixo do firmware
  na entrega ([RDWS-172]).

### Observabilidade
- Grafana: Farm Overview (leituras, diagnósticos, falhas de firmware), Gateway Overview, Fleet
  Health; alerta de frota "Silent station".
- Colunas `cfg_rej`/`up_rej`/`trg`, tabela "Firmware crashes" e alerta "Restart loop"
  ([RDWS-176]); leituras fora da faixa marcadas nas tabelas e fora dos gráficos ([RDWS-174]).

### Licença
- AGPL-3.0-only, com `src/shared/` e o client do broker em Apache-2.0; cabeçalhos SPDX
  checados no CI ([RDWS-163]).

[RDWS-28]: https://github.com/RDMSE/rdws_us/issues/28
[RDWS-153]: https://github.com/RDMSE/rdws_us/issues/153
[RDWS-155]: https://github.com/RDMSE/rdws_us/issues/155
[RDWS-157]: https://github.com/RDMSE/rdws_us/issues/157
[RDWS-161]: https://github.com/RDMSE/rdws_us/issues/161
[RDWS-163]: https://github.com/RDMSE/rdws_us/issues/163
[RDWS-165]: https://github.com/RDMSE/rdws_us/issues/165
[RDWS-167]: https://github.com/RDMSE/rdws_us/issues/167
[RDWS-169]: https://github.com/RDMSE/rdws_us/issues/169
[RDWS-172]: https://github.com/RDMSE/rdws_us/issues/172
[RDWS-174]: https://github.com/RDMSE/rdws_us/issues/174
[RDWS-176]: https://github.com/RDMSE/rdws_us/issues/176
[RDWS-178]: https://github.com/RDMSE/rdws_us/issues/178
[RDWS-180]: https://github.com/RDMSE/rdws_us/issues/180
[RDWS-182]: https://github.com/RDMSE/rdws_us/issues/182
[RDWS-184]: https://github.com/RDMSE/rdws_us/issues/184
[RDWS-188]: https://github.com/RDMSE/rdws_us/issues/188
[RDWS-199]: https://github.com/RDMSE/rdws_us/issues/199
[RDWS-201]: https://github.com/RDMSE/rdws_us/issues/201
[RDWS-203]: https://github.com/RDMSE/rdws_us/issues/203
[RDWS-205]: https://github.com/RDMSE/rdws_us/issues/205
[RDWS-210]: https://github.com/RDMSE/rdws_us/issues/210
[RDWS-212]: https://github.com/RDMSE/rdws_us/issues/212
[RDWS-216]: https://github.com/RDMSE/rdws_us/issues/216
[RDWS-219]: https://github.com/RDMSE/rdws_us/issues/219
[RDWS-221]: https://github.com/RDMSE/rdws_us/issues/221
[RDWS-223]: https://github.com/RDMSE/rdws_us/issues/223
[RDWS-224]: https://github.com/RDMSE/rdws_us/issues/224
[RDWS-225]: https://github.com/RDMSE/rdws_us/issues/225
[RDWS-231]: https://github.com/RDMSE/rdws_us/issues/231
[RDWS-236]: https://github.com/RDMSE/rdws_us/issues/236
[RDWS-241]: https://github.com/RDMSE/rdws_us/issues/241
[RDWS-244]: https://github.com/RDMSE/rdws_us/issues/244
[RDWS-248]: https://github.com/RDMSE/rdws_us/issues/248
[RDWS-251]: https://github.com/RDMSE/rdws_us/issues/251
[RDWS-252]: https://github.com/RDMSE/rdws_us/issues/252
[RDWS-258]: https://github.com/RDMSE/rdws_us/issues/258
[RDWS-259]: https://github.com/RDMSE/rdws_us/issues/259
[RDWS-265]: https://github.com/RDMSE/rdws_us/issues/265
[RDWS-268]: https://github.com/RDMSE/rdws_us/issues/268
[RDWS-269]: https://github.com/RDMSE/rdws_us/issues/269
[RDWS-187]: https://github.com/RDMSE/rdws_us/issues/187
[RDWS-298]: https://github.com/RDMSE/rdws_us/issues/298
[RDWS-300]: https://github.com/RDMSE/rdws_us/issues/300
[RDWS-302]: https://github.com/RDMSE/rdws_us/issues/302
[RDWS-303]: https://github.com/RDMSE/rdws_us/issues/303
[RDWS-304]: https://github.com/RDMSE/rdws_us/issues/304
[RDWS-342]: https://github.com/RDMSE/rdws_us/issues/342
[RDWS-344]: https://github.com/RDMSE/rdws_us/issues/344
[RDWS-349]: https://github.com/RDMSE/rdws_us/issues/349
[RDWS-189]: https://github.com/RDMSE/rdws_us/issues/189
[RDWS-308]: https://github.com/RDMSE/rdws_us/issues/308
[RDWS-310]: https://github.com/RDMSE/rdws_us/issues/310
[RDWS-311]: https://github.com/RDMSE/rdws_us/issues/311
[RDWS-314]: https://github.com/RDMSE/rdws_us/issues/314
[RDWS-316]: https://github.com/RDMSE/rdws_us/issues/316
[RDWS-318]: https://github.com/RDMSE/rdws_us/issues/318
[RDWS-320]: https://github.com/RDMSE/rdws_us/issues/320
[RDWS-322]: https://github.com/RDMSE/rdws_us/issues/322
[RDWS-323]: https://github.com/RDMSE/rdws_us/issues/323
[RDWS-326]: https://github.com/RDMSE/rdws_us/issues/326
[RDWS-327]: https://github.com/RDMSE/rdws_us/issues/327
[RDWS-338]: https://github.com/RDMSE/rdws_us/issues/338
[RDWS-336]: https://github.com/RDMSE/rdws_us/issues/336
[RDWS-334]: https://github.com/RDMSE/rdws_us/issues/334
[RDWS-332]: https://github.com/RDMSE/rdws_us/issues/332
[RDWS-330]: https://github.com/RDMSE/rdws_us/issues/330
[RDWS-283]: https://github.com/RDMSE/rdws_us/issues/283
[RDWS-290]: https://github.com/RDMSE/rdws_us/issues/290
[RDWS-273]: https://github.com/RDMSE/rdws_us/issues/273
[RDWS-271]: https://github.com/RDMSE/rdws_us/issues/271
[RDWS-270]: https://github.com/RDMSE/rdws_us/issues/270
[RDWS-272]: https://github.com/RDMSE/rdws_us/issues/272
[RDWS-274]: https://github.com/RDMSE/rdws_us/issues/274
[RDWS-275]: https://github.com/RDMSE/rdws_us/issues/275
[RDWS-278]: https://github.com/RDMSE/rdws_us/issues/278
