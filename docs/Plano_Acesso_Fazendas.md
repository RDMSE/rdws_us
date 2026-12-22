# Plano — acesso por fazenda (Fase 13c)

Plano de 2026-12-21 para a RDWS-189. Hoje qualquer usuário autenticado lê e altera todas as fazendas, e o
papel (`admin`, `operator`, `viewer`) vale para tudo. Este plano liga cada usuário às fazendas dele, com um
papel em cada uma, como a seção "Usuários e fazendas" do `rdws_web/doc/Plano_Web.md` já previa.

**Concluído em 2026-12-22.** As quatro entregas estão no QA, e a RDWS-189 foi fechada. O papel de dono
da fazenda, que A2 deixou para depois, tem seção própria no fim ("Dono da fazenda").

## Situação hoje

- `users.role` é global e vai no JWT (`sub` com o id numérico, `username`, `role`), com validade de 24 h.
- `requireAdmin` (`src/shared/utils/authorization.h`) é a única checagem de papel no `rdws_us`, usada no
  firmware e nas credenciais de device. Farms, fields, devices e sensors não checam papel nenhum.
- Cada serviço lê só as próprias tabelas. O filho guarda o `public_id` do pai (`fields.farm_public_id`,
  `devices.field_public_id`, `sensors.device_public_id`), e as capabilities internas `*.ref` resolvem um id
  de outro domínio. Todo device tem talhão (`devices.field_id NOT NULL`), então tudo chega a uma fazenda.
- O `rdws_enviro` lê `public.*` direto e leva cada rota até a fazenda num ponto só (`resolveFarm`), onde a
  checagem entra.
- Usuários são criados por `scripts/rdws_user.sh`. Não há API de usuários.
- Com `RDWS_AUTH_MODE=apikey`, a identidade não tem `role`. QA e produção usam `jwt`.

## Modelo

```
farm_members
  farm_id    bigint  → farms.id, ON DELETE CASCADE
  user_id    bigint  → users.id, ON DELETE CASCADE
  role       'operator' | 'viewer'
  updated_by text, updated_at
  PRIMARY KEY (farm_id, user_id)
```

A tabela é do domínio da fazenda (`farm_service`). O `admin` continua global e vê tudo, sem precisar de
linha em `farm_members`. Para os outros, o papel que vale numa fazenda é o da linha dela, e sem linha o
usuário não vê a fazenda.

## Como a checagem funciona

- **`farm.access`**, capability interna do `farm_service`. Recebe o usuário e a fazenda (`public_id`) e
  devolve o papel dele nela, ou nenhum. **`farm.memberships`** devolve as fazendas do usuário, para filtrar
  as listas.
- **Um helper em `src/shared`**, `requireFarmRole(request, farmPublicId, minimo)`, faz a pergunta pelo
  `FarmServiceClient` e devolve o 403 pronto, no mesmo estilo de `requireAdmin`. Pedido sem identidade
  HTTP (chamada interna, simulador) passa, como hoje.
- **Cada serviço chega à fazenda pelo que já guarda.** O `field_service` tem a fazenda na própria linha. O
  `device_service` pergunta ao `field.ref`, que passa a devolver também a fazenda. O `sensor_service` pergunta
  ao `device.ref`, que passa a devolver a fazenda pelo mesmo caminho. Leituras, config e diagnóstico do
  device usam o caminho do device ou do sensor.
- **Listas.** `farm.list` filtra no próprio SQL. As outras recebem as fazendas por `farm.memberships` e
  descem pelos `*.ref` em lote (talhões das fazendas, devices dos talhões), sem ler tabela de outro domínio.
- São 2 a 4 idas ao broker a mais por pedido. Na escala de hoje isso é pouco. Um cache curto entra só se a
  medida mostrar que precisa (A6).

## Decisões (aceitas em 2026-12-21)

| # | Pergunta | Decisão |
|---|---|---|
| A1 | O que `users.role` passa a significar? | Só se o usuário é `admin` (global). Para os outros, vale o papel de cada fazenda, e o `role` do usuário fica como padrão sugerido ao adicioná-lo a uma fazenda |
| A2 | Quem adiciona e tira membros? | Só o `admin`, por enquanto. Um papel de dono da fazenda que gerencia os próprios membros fica para quando houver cliente. Planejado em 2026-12-22, na seção "Dono da fazenda" |
| A3 | Quem cria e apaga fazendas? | Só o `admin`, porque criar uma fazenda é cadastrar um cliente. Editar a fazenda, e criar, editar e apagar talhões, devices e sensores dela, é do `operator` daquela fazenda |
| A4 | Fora da fazenda, 403 ou 404? | 403, como diz a issue e como os outros erros de papel. O UUID já impede a enumeração, e o console consegue explicar "sem acesso" em vez de "não existe" |
| A5 | O papel por fazenda vai no JWT? | Não. O token fica como está e a consulta é feita a cada pedido, assim tirar alguém de uma fazenda vale na hora, e não em até 24 h |
| A6 | Cache das permissões nos serviços? | Não na primeira versão. Medir no QA e pôr um cache de poucos segundos só se precisar |
| A7 | O que acontece com quem já existe no deploy? | A migração dá a cada usuário ativo que não é `admin` uma linha em cada fazenda existente, com o `role` atual dele. No deploy nada muda para ninguém, e o `admin` ajusta depois |
| A8 | E a API de usuários? | Só `GET /users` (`admin`), para escolher quem adicionar no console. Criar, trocar senha e desativar continuam no `rdws_user.sh` |
| A9 | Como o console sabe o papel do usuário numa fazenda? | `farm.get` e `farm.list` devolvem `access` (`admin`, `operator` ou `viewer`) para quem pediu. O `useIsWriter` do console passa a olhar a fazenda, não o token |
| A10 | Firmware (imagens e rollouts)? | Continua só `admin`, global. Um rollout atinge devices de várias fazendas |
| A11 | Modo `apikey`? | Sem papel, a chave não é membro de nada, e passa a ver só o que não é de fazenda. Não é usado no QA nem em produção. Fica escrito no README |
| A12 | E o Grafana? | Fora deste plano. Os usuários dele são outros, e no QA só o dono entra |

## Entregas

| # | Entrega | Onde | O que entra |
|---|---|---|---|
| 1 | Membros (RDWS-342) | `rdws_us` | V28 `farm_members` com a carga de A7, `farm.access`, `farm.memberships`, `GET /farms/{id}/members`, `PUT` e `DELETE /farms/{id}/members/{userId}`, `farm.list` e `farm.get` filtrados e com `access`, A3 nas fazendas, `GET /users` |
| 2 | Checagem nos domínios | `rdws_us` | `requireFarmRole`, fazenda nos `*.ref`, talhões, devices, sensores, leituras, config e diagnóstico com 403 e listas filtradas. `apiVersion` 6 e release v0.7.0 |
| 3 | Enviro | `rdws_enviro` | `resolveFarm` e `resolveDevice` checam `public.farm_members`, e quem escreve regras e reconhece alarmes é o `operator` daquela fazenda |
| 4 | Console | `rdws_web` | Seção "Membros" na página da fazenda (`admin`), botões pelo `access` da fazenda, mensagem de "sem acesso" no 403 |

A entrega 1 é a RDWS-342. A pré-visualização do delete da fazenda, que era aberta a qualquer usuário
autenticado, passou a pedir acesso à fazenda; apagar de fato continua só com o `admin`.

A entrega 2 é a RDWS-344. Nenhum `PUT` de talhão ou de device troca o pai, então mover entre fazendas
não existe na API e não precisou de checagem. O helper ficou como `checkFarm` e `farmScopeOf`, em
`src/shared/utils/farm_access.h`, e o delete de talhão, device e sensor passou para o `operator` da
fazenda. No e2e, uma leitura de sensor pedida por um membro levou ~7 ms, contra ~4 ms do `admin`
(sem a consulta): o cache de A6 não é preciso por ora.

A entrega 3 é a ENV-88 no `rdws_enviro`, com a RDWS-WEB-55 na página de alarmes do console. O enviro lê
`public.farm_members` direto, com um `GRANT SELECT` que o dono do banco aplica (`db/setup/qa_grants.sql`), e
reusa `callerOf` e `requireFarmRole` deste repositório, então os 403 dizem o mesmo. Regras e alarmes, que
vêm pelo id numérico, chegam à fazenda pela regra. O deploy do enviro falha, dizendo a tabela, se o grant
faltar.

A entrega 4 é a RDWS-WEB-53. Os botões do console seguem o `access` da fazenda, a página da fazenda ganhou
a seção "Membros" para o `admin`, e uma página sem acesso mostra "Sem acesso".

Cada entrega vai ao QA antes da seguinte. A 1 não muda nada para quem já existe (A7). A 2 é a que fecha o
acesso cruzado.

## Testes

- Unitários em cada serviço, com o `FarmServiceClient` falso respondendo o papel.
- E2E com três usuários (um `admin`, um `operator` na fazenda A e um `viewer` na B). Cada um tenta ler,
  criar, editar e apagar em cada nível (fazenda, talhão, device, sensor, leituras) nas duas fazendas.
- No QA, com o `rdias_viewer` e um usuário `operator` de teste, nunca com a estação 12 em rotação de
  credencial.

## Cuidados

- Uma rota que esquecer a checagem continua aberta. A entrega 2 traz um teste que percorre o
  `routes.json` e falha se alguma rota de domínio de fazenda não tiver caso de 403.
- O `admin` sem linha em `farm_members` precisa continuar vendo tudo. Um teste cobre isso.
- O simulador e as chamadas internas não têm identidade HTTP e continuam passando.

## Dono da fazenda (A2)

Plano de 2026-12-22, decisões B1–B6 aceitas no mesmo dia. Hoje só o `admin` lista, adiciona, troca e
remove membros (`requireAdmin` em `farm_member.list`, `.set` e `.delete`), e o `GET /users`, que dá os
nomes para escolher, também é só dele. Com um cliente de verdade, quem cuida da equipe de uma fazenda é
o dono dela, sem depender do `admin` para cada pessoa.

### Modelo

Um papel novo por fazenda, o `owner`, acima do `operator`. O dono faz tudo o que o `operator` faz e,
além disso, gerencia os membros da fazenda dele. A ordem passa a ser `viewer` < `operator` < `owner` <
`admin`, e uma checagem que pede `operator` aceita o dono. Criar e apagar a fazenda continua só com o
`admin` (A3), assim como credenciais e firmware (A10).

### Decisões (aceitas em 2026-12-22)

| # | Pergunta | Decisão |
|---|---|---|
| B1 | Como guardar o papel? | Um tipo novo, `farm_role` (`owner`, `operator`, `viewer`), só para `farm_members.role`, numa V29. Pôr `owner` no `user_role` o tornaria válido também em `users.role`, onde não significa nada |
| B2 | Quem nomeia donos? | Só o `admin`. O dono adiciona, troca e remove `operator` e `viewer`, mas não mexe em linha de `owner`, nem na própria. Um dono não tira o outro nem se tranca fora |
| B3 | Como o dono escolhe quem adicionar? | Digita o nome de usuário exato. O `GET /users` continua só do `admin`, porque mostraria ao dono os usuários de todos os clientes. O 404 para um nome que não existe revela se o nome existe, o que é aceitável. Criar usuário continua com o `admin` (`scripts/rdws_user.sh`) |
| B4 | O que muda no deploy? | Nada. A V29 não cria dono nenhum; o `admin` nomeia depois |
| B5 | Versão da API | `apiVersion` 7, porque `access` e o papel dos membros podem vir como `owner`. Release v0.8.0 |
| B6 | E o `rdws_enviro`? | Ele lê o papel com o `farmRoleFromString` do `rdws_us`, e na v0.7.0 `owner` é "sem acesso". O enviro vai para a v0.8.0 antes do primeiro dono no QA: release, enviro, e só então nomear donos |

### Entregas

| # | Entrega | Onde | O que entra |
|---|---|---|---|
| 1 | Papel `owner` | `rdws_us` | V29 `farm_role`, `FarmRole::Owner`, `farm_member.*` abertos ao dono da fazenda com a regra de B2, `access: owner` em `farm.get` e `farm.list`, `apiVersion` 7 e release v0.8.0 |
| 2 | Enviro | `rdws_enviro` | `GIT_TAG` v0.8.0 e um teste de que o dono escreve regras e reconhece alarmes |
| 3 | Console | `rdws_web` | Seção "Membros" para `admin` e dono; para o dono, o usuário é um campo de texto em vez da lista; a opção "Dono" no papel só para o `admin`; selo "Dono" na página da fazenda |

A entrega 1 é a RDWS-349. As regras de B2 ficaram no `FarmMemberService`, que responde 404 para uma
fazenda que não existe e 403 para quem está abaixo de `owner` antes de procurar o usuário, então quem não
gerencia a fazenda não descobre nomes por ela. A V29 apaga o CHECK da V28 pelo nome
(`farm_members_role_check`) e converte as linhas pelo texto.

### Testes

- Unitários no `farm_service`: o dono lista, adiciona, troca e remove `operator` e `viewer` na fazenda
  dele; recebe 403 ao nomear ou mexer num `owner`, ao mexer na própria linha e em outra fazenda; o
  `operator` e o `viewer` continuam sem acesso aos membros.
- `FarmRole`: `owner` passa nas checagens de `operator` e não nas de `admin`.
- No QA, com um usuário de teste nomeado dono de uma fazenda só depois que o enviro estiver na v0.8.0.
