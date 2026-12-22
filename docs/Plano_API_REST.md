Data: 2026-06-17

# Plano API REST - Sensor Analysis System

Cada recurso é um microserviço independente que se conecta ao gateway pelo socket existente e se registra com suas capabilities. O gateway roteia as requisições HTTP para o microserviço correto via EventRouter, usando a combinação `método HTTP + path` para resolver a capability.

---

## Endpoints e Capabilities

### AuthService

| Método | Path          | Capability   | Descrição                              |
|--------|---------------|--------------|----------------------------------------|
| POST   | /auth/login   | auth.login   | Recebe credenciais, retorna JWT Bearer; `429` por 1 minuto depois de 5 senhas erradas seguidas do mesmo usuário |
| GET    | /users        | user.list    | `[{username, role, active}]`, por nome, sem email nem id. **Só admin** (RDWS-342) |

> Endpoint público — bypass de autenticação no gateway. Todos os demais endpoints requerem Bearer token.

O `user.ref` é interno (sem rota, `403` para quem chega com identidade HTTP): resolve um `username`
ou uma lista de `ids` internos em `[{id, username, role, active}]`, para os outros serviços não lerem
a tabela `users`. Criar usuário, trocar senha e desativar continuam no `scripts/rdws_user.sh`.

---

### Acesso por fazenda (RDWS-342, RDWS-344, RDWS-349, `apiVersion` 7, `docs/Plano_Acesso_Fazendas.md`)

O `admin` vê todas as fazendas. Os outros veem só as fazendas de que são membros (`farm_members`), com
o papel daquela fazenda, `owner`, `operator` ou `viewer`. Fora dela, `403` "Forbidden: no access to this farm";
uma fazenda que não existe continua `404`. A V28 deu a cada usuário que não é admin, ativo ou não, uma
linha em cada fazenda que já existia, com o papel que ele tinha.

A regra vale para tudo o que fica abaixo da fazenda: talhões, devices, sensores, leituras, config e
diagnóstico do device. O `viewer` lê, e o `operator` também cria, edita e apaga talhões, devices e
sensores da fazenda e muda a config dos devices dela. O `owner` faz o mesmo e gerencia os membros da
fazenda. Criar e apagar a fazenda, as credenciais dos devices e o firmware continuam só com o `admin`.

- **Por id** (`GET /devices/{id}`, `PUT /sensors/{id}`, `/sensors/{id}/readings`...): `403` fora da
  fazenda, `404` para um id que não existe.
- **Listas com filtro** (`?farm_id`, `?field_id`, `?device_id`): `403` se o pai é de uma fazenda sem
  acesso.
- **Listas sem filtro** (`GET /fields`, `/devices`, `/sensors`): só o que está nas fazendas do usuário,
  e uma lista vazia se ele não tem nenhuma.
- Uma API key não é membro de nada, e recebe `403` e listas vazias. As chamadas entre serviços (sem
  identidade HTTP) não passam por essa checagem.
- O teste `RouteAccess` falha se uma rota nova entrar no `routes.json` sem dizer se é pública, só
  admin ou de fazenda.

---

### Deletes com prévia (RDWS-251)

Os quatro deletes (fazenda, campo, device, sensor) apagam em cascata tudo o que está abaixo: campos,
devices, sensores, leituras, telemetria, credenciais, config e firmware (e os derivados do
rdws_enviro). Por isso, **sem `?preview=false` nada é apagado**: a resposta diz o que iria junto.

- `DELETE /devices/{id}` ou `?preview=true`: `200` com `{"preview": true, "deleted": false,
  "counts": {...}}`. Quem vê a fazenda (RDWS-342, RDWS-344).
- `DELETE /devices/{id}?preview=false`: apaga, e responde o mesmo com `"deleted": true` e o que foi
  junto. Campo, device e sensor: o `operator` da fazenda (RDWS-344). Fazenda: **só admin**. `403` para
os outros. Vai para o log com quem pediu.
- `preview` com outro valor: `400`, nada apagado. Id inexistente: `404`.
- `counts` traz só os níveis abaixo da entidade: `fields`, `devices`, `sensors`, `readings`,
  `telemetry`. A contagem e o delete acontecem na mesma transação, com a entidade e os devices e
  sensores abaixo dela travados: nenhuma leitura entra entre uma e outro.

### FarmService

| Método   | Path          | Capability      | Descrição                 |
|----------|---------------|-----------------|---------------------------|
| GET      | /farms        | farm.list       | As fazendas de quem pede (todas para o admin), cada uma com `access` |
| GET      | /farms/{id}   | farm.get        | Busca fazenda por id, com `access`; `403` para quem não é membro |
| POST     | /farms        | farm.create     | Cria nova fazenda, sem membros. **Só admin** |
| PUT      | /farms/{id}   | farm.update     | Atualiza fazenda. `operator` daquela fazenda, ou admin |
| DELETE   | /farms/{id} | farm.delete | Prévia do que vai junto, para quem vê a fazenda; `?preview=false` remove (admin) |
| GET      | /farms/{id}/members | farm_member.list | `[{username, role, active, updated_at, updated_by}]`, por nome. Admin, ou `owner` daquela fazenda |
| PUT      | /farms/{id}/members/{username} | farm_member.set | `{"role": "owner" \| "operator" \| "viewer"}`: acrescenta ou troca o papel, devolve o membro. Admin, ou `owner` daquela fazenda para `operator` e `viewer` |
| DELETE   | /farms/{id}/members/{username} | farm_member.delete | Tira o membro. Admin, ou `owner` daquela fazenda para `operator` e `viewer` |

`access` é o papel de quem pede naquela fazenda: `admin`, `owner`, `operator` ou `viewer`. O `owner` faz o
que o `operator` faz e gerencia os membros, mas só o admin nomeia, troca ou tira um `owner`, e um `owner`
não mexe na própria linha (`403`). O `owner` escolhe quem adicionar pelo nome exato, porque `GET /users`
continua só do admin. Um usuário desativado
continua membro, e volta a ver as fazendas dele se for ativado de novo. Acrescentar um admin dá `400`,
porque ele já vê tudo; usuário, fazenda ou membro inexistente dá `404`.

Internas, sem rota: `farm.access` (`user_id`, `public_id` → o papel do usuário na fazenda, ou `null`,
com os dois ids dela) e `farm.memberships` (`user_id` → `[{id, public_id, role}]`), usadas pelas
checagens dos outros serviços. Para chegar à fazenda, `device.ref` e `sensor.ref` devolvem também
`farm_public_id`, e as listas descem por `field.in_farms` e `device.in_farms` (`farm_ids` → os talhões
ou devices dessas fazendas), todas internas.

Contorno e área, em `/farms` e `/fields` (RDWS-330, RDWS-334):

- `POST` e `PUT` aceitam `geometry`: um `Polygon` GeoJSON, ou um `MultiPolygon` quando a terra está em
  partes separadas. Longitude antes da latitude, com buracos se houver e até 5000 pontos no total. O
  `GET` devolve WKT, `POLYGON` ou `MULTIPOLYGON`, como foi enviado.
- A área é `area_ha`, sempre em hectares (RDWS-332, `apiVersion` 5). Mostrar em outra unidade fica com o
  cliente.
- Com contorno, a `area_ha` é a soma das partes, sem os buracos, e mandar `area_ha` dá `400`. Sem
  contorno, ela pode ser digitada.
- No `PUT`, omitir `geometry` ou `area_ha` mantém, e `null` apaga. Apagar o contorno mantém a última área.
  O contorno é trocado inteiro: para acrescentar uma parte, mande todas.
- Um contorno que se cruza, não fecha ou sai dos limites do mapa dá `400` com o motivo, e nada é gravado.
  O mesmo vale para partes que se sobrepõem ou dividem uma borda. Partes que só se tocam num ponto passam.
- O `location` da fazenda é independente do contorno.

### FieldService

| Método   | Path           | Capability     | Descrição                       |
|----------|----------------|----------------|---------------------------------|
| GET      | /fields        | field.list     | Lista campos (filtro: farm_id)  |
| GET      | /fields/{id}   | field.get      | Busca campo por id              |
| POST     | /fields        | field.create   | Cria novo campo                 |
| PUT      | /fields/{id}   | field.update   | Atualiza campo                  |
| DELETE   | /fields/{id} | field.delete | Prévia do que vai junto; `?preview=false` remove (admin) |

O contorno e a área seguem as mesmas regras da fazenda, descritas no FarmService. O nome antigo da
área, `area`, dá `400`.

### DeviceService

| Método   | Path             | Capability       | Descrição                         |
|----------|------------------|------------------|-----------------------------------|
| GET      | /devices         | device.list      | Lista devices (filtro: field_id)  |
| GET      | /devices/{id}    | device.get       | Busca device por id               |
| POST     | /devices         | device.create    | Registra novo device              |
| PUT      | /devices/{id}    | device.update    | Atualiza device                   |
| DELETE   | /devices/{id} | device.delete | Prévia do que vai junto; `?preview=false` remove (admin) |

`name` é opcional (até 100 caracteres, pode repetir) e vem como `null` quando não há nome. No `PUT`,
omitir `name` mantém o atual e `null` apaga, como `elevation_m`.

`location` (`lat` e `lng`) é opcional no `POST` e no `PUT` (RDWS-336). No `PUT`, omitir mantém e `null`
apaga. Uma posição gravada assim fica: as coordenadas que o device mandar depois são ignoradas, com uma
linha no log, até ela ser apagada. Os `GET` devolvem `location` em WKT e `location_source`: `manual`,
`device` (a que ele mandou) ou `null`, sem posição.

Os dois `GET` trazem `has_active_key`: `false` se a chave foi revogada, ou se o device nunca teve uma
(cadastrado antes das credenciais). Nos dois casos `credential/rotate` responde `404`, e só recriando o
device ele ganha outra chave. A chave e a identidade nunca saem aqui.

Os dois `GET` trazem também a comunicação do device, pela view `device_liveness`, a mesma do alerta de
estação silenciosa:

- `last_seen`: quando o servidor recebeu o último dado; `null` se nunca recebeu.
- `expected_interval_s`: de quanto em quanto tempo ele deve enviar, pela config.
- `silent`: `true` sem dados há mais de 3 vezes esse intervalo, ou se nunca enviou. Não olha o
  `status`: um device em `maintenance` também aparece silencioso.

#### ✅ Rotação e revogação de credencial via REST (2026-10-05)

`device_credential.rotate` e `device_credential.revoke` existem no `DeviceService`
(`Plano_DeviceCredentials.md` §6) e eram **internos de propósito** (fora do `routes.json`)
até 2026-10-05. Sem rota HTTP, uma chave vazada não podia ser trocada sem apagar e
recriar o device. Caso real: a PSK do device 12 (QA, `rdws_weather_node` de bancada)
apareceu num log de debug em 2026-10-02 e ficou sem rotação por falta dessa rota.

| Método | Path                                | Capability                | Descrição                                             |
|--------|-------------------------------------|---------------------------|-------------------------------------------------------|
| POST   | /devices/{id}/credential/rotate     | device_credential.rotate  | Gera nova PSK (retornada uma única vez), revoga a atual |
| POST   | /devices/{id}/credential/revoke     | device_credential.revoke  | Revoga a PSK ativa                                    |
| POST   | /firmware-images                    | firmware_image.create     | Admin. Registra um arquivo já no volume, pelo SHA-256 (`Plano_OTA.md`) |
| GET    | /firmware-images                    | firmware_image.list       | Admin. Imagens, da mais nova, e os devices que têm cada uma como alvo |
| POST   | /firmware-images/{id}/withdraw      | firmware_image.withdraw   | Admin. Deixa de oferecer; as instaladas não mudam |
| PUT    | /devices/{id}/firmware-target       | firmware_target.set       | Admin. `{"imageId", "allowBench"}`; `imageId` null remove |
| POST   | /devices/{id}/firmware-target/retry | firmware_target.retry     | Admin. Nova tentativa depois de uma rejeição |
| PUT    | /devices/{id}/firmware-ota          | firmware_ota.set          | Admin. `{"enabled"}`; todo device nasce sem permissão |
| GET    | /devices/{id}/firmware-status       | firmware.status           | Admin. Build declarado, alvo, permissão e estado |
| POST   | /firmware-rollouts                  | firmware_rollout.create   | Admin. `{"imageId", "waves": [[device, ...], ...], "allowBench"?, "soakSeconds"?}`; nada sai ainda (`Plano_OTA.md`, O17) |
| GET    | /firmware-rollouts                  | firmware_rollout.list     | Admin. Rollouts, do mais novo; o estado de cada device só nos ativos |
| GET    | /firmware-rollouts/{id}             | firmware_rollout.get      | Admin. Ondas, estado de cada device, próxima onda e quem a segura |
| POST   | /firmware-rollouts/{id}/release     | firmware_rollout.release  | Admin. Libera a próxima onda; `409` antes do soak ou depois de uma rejeição |
| POST   | /firmware-rollouts/{id}/stop        | firmware_rollout.stop     | Admin. Nenhuma onda sai mais; os alvos já definidos ficam |

- Restrito a `admin`, porque é operação sensível. A resposta do `rotate` traz a chave
  em claro, como no `device.create`. A checagem fica no handler (`requireAdmin()` em
  `AppDeviceService.cpp`): com identidade injetada pelo gateway, exige a claim
  `role = admin` (senão `403`); sem identidade (modo `none` em dev, ou invoke interno),
  passa, como as demais rotas.
- O id vem do path (`{id}`); invokes internos ainda podem mandar `device_id` no corpo.
- Requests no Bruno: `Devices/Rotate Device Credential` e `Revoke Device Credential`.
- Quando o `rotate` passar a valer pra hardware em campo, entra o grace period que o
  `Plano_DeviceCredentials.md` §6 adiou.
- ✅ PSK do device 12 rotacionada e placa reprovisionada com `rdws psk set` (2026-10-05).

### DeviceConfigService

| Método   | Path                         | Capability              | Descrição                       |
|----------|------------------------------|-------------------------|---------------------------------|
| GET      | /devices/{id}/config         | device_config.get       | Busca configuração do device (com `version`) |
| PATCH    | /devices/{id}/config         | device_config.update    | Atualiza por *merge patch* (RFC 7396)        |

- A config é 1:1 com o device e nasce vazia (`{}`) junto com ele, por trigger (V3); por isso
  não há `create` nem `delete` (rotas removidas no RDWS-16). `version` é controlada pelo banco
  (V12) e sobe a cada mudança.
- No `PATCH`, chave omitida fica como está, `null` remove a chave e uma lista é substituída
  inteira. Para `weather_station` real, a config mesclada é validada contra um JSON Schema
  estrito, os `onboard[].sensor_id` precisam ser sensores do device do tipo do canal, e as
  regras de `triggers[]` são conferidas contra o resto da config (RDWS-172). Erro → `400`.
- O corpo do `PATCH` aceita uma `version` opcional, a que o cliente leu antes de editar (RDWS-323).
  Se a config já está em outra, a resposta é `409`, com a atual em `details.version`, e nada é
  gravado; a versão é conferida no mesmo `UPDATE` que grava. Sem `version`, vale a última
  gravação. O sucesso devolve `data.version`, que só sobe se a config mudou.
- `onboard[].sensor_id` é o UUID do sensor nos dois sentidos (RDWS-322, `apiVersion` 4), e o que o
  `GET` devolve pode ser mandado de volta no `PATCH` sem mudar a config nem a `version`. O banco e
  a estação continuam com o número do protocolo: o `device_config_service` traduz na borda, e o
  `ingestion_service` lê a config gravada pela capability interna `device_config.ref`, sem rota e
  recusada a clientes HTTP. Se o sensor foi apagado, o `GET` traz `null` nesse canal, e qualquer
  `PATCH` dá `400` até o canal apontar para outro sensor ou sair da lista.
- Só a config de `weather_station` real tem formato conhecido; a dos simulados e a dos outros tipos
  é gravada e devolvida como veio, sem tradução.
- Chaves aceitas pelo firmware: README do `rdws_weather_node`, "Configuração pelo backend".

### SensorService

| Método   | Path             | Capability       | Descrição                           |
|----------|------------------|------------------|-------------------------------------|
| GET      | /sensors         | sensor.list      | Lista sensores (filtro: device_id)  |
| GET      | /sensors/{id}    | sensor.get       | Busca sensor por id                 |
| POST     | /sensors         | sensor.create    | Registra novo sensor                |
| PUT      | /sensors/{id}    | sensor.update    | Atualiza sensor                     |
| DELETE   | /sensors/{id} | sensor.delete | Prévia do que vai junto; `?preview=false` remove (admin) |

### SensorReadingService *(somente leitura — append-only)*

| Método   | Path                          | Capability              | Descrição                                      |
|----------|-------------------------------|-------------------------|------------------------------------------------|
| GET      | /sensors/{id}/readings        | sensor_reading.list     | Lista leituras por sensor e janela de tempo    |
| GET      | /sensors/{id}/readings/{rid}  | sensor_reading.get      | Busca leitura específica por id                |

Lista de leituras (RDWS-259):

- `from` e `to` são opcionais, e cada um inclui o próprio instante: só `from` traz dali em diante,
  só `to` traz até ali, os dois uma janela, nenhum as mais recentes.
- A ordem é sempre da mais nova para a mais antiga, e a resposta tem no máximo `limit` leituras:
  numa janela com mais do que isso, as mais recentes dela.
- `limit`: padrão 1000, máximo 10000. Um valor que não seja um número inteiro de 1 a 10000 (`abc`,
  `0`, `-1`, `10001`, `+5`) recebe `400`.
- Não há paginação: para ir mais para trás, um `to` anterior à leitura mais antiga recebida.

Leituras agregadas (RDWS-327), para gráficos de intervalos longos: `?from=...&to=...&bucket=1h`.

- `bucket`: `5m`, `15m`, `1h` ou `6h`, contados em UTC a partir da meia-noite. Cada item traz `start`
  (início do período), `avg`, `min`, `max` e `count`, do mais novo para o mais antigo.
- `from` e `to` são obrigatórios, em UTC (`2026-12-01T00:00:00Z`), e cada um inclui o próprio instante.
  O primeiro e o último período só contam as leituras dentro do intervalo.
- Leituras fora da faixa plausível (flag `0x4000`) ficam de fora. Um período sem leitura válida não
  aparece na resposta.
- A resposta é sempre completa: um intervalo com mais de 10000 períodos recebe `400`. `limit` junto
  com `bucket` também.

---

## Roteamento no EventRouter

O EventRouter resolve a capability pela combinação `method + path`. Exemplo de regras:

```json
{ "method": "GET",    "path": "/farms",      "capability": "farm.list"   },
{ "method": "GET",    "path": "/farms/{id}", "capability": "farm.get"    },
{ "method": "POST",   "path": "/farms",      "capability": "farm.create" },
{ "method": "PUT",    "path": "/farms/{id}", "capability": "farm.update" },
{ "method": "DELETE", "path": "/farms/{id}", "capability": "farm.delete" }
```

Os `pathParameters` (ex: `{id}`) são extraídos pelo gateway e injetados no `LambdaEvent`, disponíveis para o microserviço sem parsing adicional.

---

## Contrato de Payload

Todos os requests seguem o contrato `LambdaEvent` já estabelecido no gateway.

### Exemplos

**GET /farms/42**
```json
{
  "pathParameters": { "id": "42" }
}
```

**POST /farms**
```json
{
  "body": {
    "name": "Fazenda São João",
    "location": { "lat": -15.7801, "lng": -47.9292 }
  }
}
```

**GET /sensors/7/readings**
```json
{
  "pathParameters": { "id": "7" },
  "queryStringParameters": {
    "from": "2026-06-01T00:00:00Z",
    "to": "2026-06-17T23:59:59Z",
    "limit": "5000"
  }
}
```

---

## Observações

- `SensorReadingService` não expõe POST/PUT/DELETE — é somente leitura via REST. A escrita de
  leituras de sensor é um pipeline totalmente separado do gateway HTTP: device → CoAP →
  `IngestionService` → RabbitMQ → `ReadingWriterService` → banco (ver `Plano_Ingestion.md`).
  Não confundir com o `PersistenceService` da Fase 10a do `Plano_Gateway_HTTP.md`, que grava
  apenas telemetria operacional do próprio gateway (`request_history`/`capability_metrics`),
  sem relação com leituras de sensor.
- Filtros hierárquicos (ex: campos de uma fazenda) são passados via `queryStringParameters` (`farm_id`, `field_id`, `device_id`).
- Todos os microserviços se autenticam pelo mesmo mecanismo do gateway (API key ou JWT Bearer).
- Implementação de cada microserviço segue o mesmo padrão dos demais serviços existentes no projeto.
