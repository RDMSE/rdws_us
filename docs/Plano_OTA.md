Data: 2026-11-25

# Plano de OTA (atualização de firmware pela rede)

Como uma estação recebe, valida e adota uma imagem nova sem cabo, e como o servidor sabe quem roda o
quê. Cobre os dois repositórios: `rdws_us` (registro, entrega, acompanhamento) e
`rdws_weather_node` (download, troca, rollback).

**Estado:** decisões aceitas em 2026-11-25, revistas no mesmo dia com uma revisão externa (O11 a O20);
fases 0 (RDWS-WE-016), 1 (RDWS-241, RDWS-WE-018), 2 (RDWS-244), 3 (RDWS-248), 4 (RDWS-WE-022 a 025), 5 (RDWS-WE-033 e 034), 6 (RDWS-263), 7 (RDWS-265) e 8 (RDWS-278) feitas, e a O12 (RDWS-WE-029). Todas as fases do plano
estão feitas.

## Decisões (2026-11-25)

O motivo de cada uma está na seção indicada.

| # | Pergunta | Decisão | Seção |
|---|---|---|---|
| O1 | Onde ficam as imagens? | Arquivo em volume do servidor; metadados no Postgres | 3 |
| O2 | Quem entrega os blocos? | Processo novo (`firmware_service`), porta CoAP/DTLS própria | 4 |
| O3 | Como o device fica sabendo? | Oferta no `2.04`, só a quem declara suporte | 5 |
| O4 | Como o alvo é escolhido? | Por device, manual, só admin | 3 |
| O5 | Como se evita o laço baixar → reverter → baixar? | Device memoriza e declara a imagem rejeitada; servidor não a oferece | 6 |
| O6 | Quando o device baixa e reinicia? | Depois de enviar os dados; para se um edge trigger disparar; reinicia assim que verificar | 6 |
| O7 | Como se impede imagem da placa errada? | Classe da placa na imagem, conferida pelo device e pelo MCUboot | 7 |
| O8 | Como a imagem entra no registro? | Script na máquina de desenvolvimento; a chave nunca vai para o servidor | 3 |
| O9 | A estação 12 recebe a variante de bancada? | Sim, até haver release; a variante fica registrada | 3 |
| O10 | O download tem limite de tempo por ciclo? | Sim, configurável; sem limite no Wi-Fi, ligado no NB-IoT | 6 |
| O11 | O que confirma a imagem, e o que uma volta significa? | Só um `2.04` confirma; 24 h de prazo; a volta só rejeita com prova de falha, ou na segunda vez | 6 |
| O12 | Proteção contra downgrade? | Contador de segurança no MCUboot; feita em 2026-12-01 (RDWS-WE-029) | — |
| O13 | O que a retomada garante? | Ponto salvo só em limite de setor, depois de gravar e conferir | 6 |
| O14 | Como se impede gravar além do `slot1`? | Tamanho conferido no servidor e no device, contra o `slot1` menos o trailer | 6 |
| O15 | Como se protege uma estação da variante de bancada? | O servidor recusa `bench` sem `allowBench`, e o histórico registra | 3 |
| O16 | Quem arbitra a QSPI? | O driver serializa; o OTA nunca segura mais que um setor de 4 KB | 6 |
| O17 | Como não atualizar a frota de uma vez? | Device nasce sem permissão (`ota_enabled`); ondas na fase 8; limite de downloads simultâneos | 3, 4 |
| O18 | Como se desfaz uma rejeição? | Nova tentativa pedida pelo admin, com um número que o device compara | 5, 6 |
| O19 | Como a publicação evita arquivo pela metade? | Copia com nome temporário e renomeia antes de registrar | 3 |
| O20 | E se o alvo muda ou é retirado no meio do download? | Outra oferta descarta a parcial; `4.04` larga o ciclo e a parcial fica | 6 |

**Têm prazo, porque o MCUboot não se atualiza em campo:** a O7, feita na fase 0, e a **O12**, feita em
2026-12-01 (RDWS-WE-029). As duas valem só nas estações cujo bootloader foi gravado depois delas.

## 1. O que já existe

| Peça | Situação | Onde |
|---|---|---|
| MCUboot: swap, confirmação, rollback, assinatura ECDSA-P256 | Validado na estação 12 (2026-11-25) | RDWS-WE-012 |
| Imagem em teste até o primeiro `2.04` de leituras; 3 h de limite (passa a 24 h na fase 5, O11) | Validado com 300 s | RDWS-WE-012 |
| Laço de boot da imagem confirmada | Validado | RDWS-WE-014 |
| `slot1`: 864 KB na QSPI; imagem atual de ~274 KB | Medido | RDWS-WE-012 |
| `fw_version` e `fw_build` (8 bytes do build ID) a cada ciclo, em `device_telemetry` | Em uso | `Plano_Telemetria.md` D2 |
| Corpo no `2.04` quando a config mudou | Em uso | `Plano_Telemetria.md` D11 |
| PSK por device, cache por `device_credential.list_active` | Em uso | `Plano_DeviceCredentials.md` |

Falta: guardar imagens, dizer ao device qual é a dele, entregá-la, e o device baixá-la. Hoje o
`scripts/slot1_load.sh` e o `img try` fazem esse papel pelo cabo.

### Lições que restringem o desenho

- **RDWS-157:** uma operação longa na thread CoAP única da ingestão atrasou os envios da estação em
  cerca de um dia. Nenhum byte de imagem passa por essa thread.
- **Trailer do slot0:** gravar por cabo com uma imagem em teste faz o MCUboot reverter no boot
  seguinte. A documentação de bancada já avisa.
- **QSPI compartilhada:** `slot1` e o LittleFS dos registros dividem a mesma memória. A aplicação
  apaga em setores de 4 KB dentro da partição; nunca além de `slot1`.

## 2. Visão geral

```
 máquina de dev            servidor                                   estação
 ──────────────            ────────                                   ───────
 west build + assina
 fw_publish ─────────────▶ registro (Postgres) + arquivo (volume)
                           admin escolhe o alvo do device
                           ingestion ◀── pack com fw_build, ota ───── ciclo de envio
                                     ─── 2.04 { fw: oferta } ───────▶ guarda a oferta
                           firmware_service ◀── GET bloco N ───────── baixa para o slot1
                                            ─── bloco N ────────────▶ confere SHA-256
                                                                      img try, reinicia
                                                                      MCUboot: swap, em teste
                           ingestion ◀── pack com fw_build novo ───── 2.04 confirma
```

## 3. Registro de imagens e alvo por device (rdws_us)

**O1.** O arquivo assinado (`zephyr.signed.bin`) fica num volume, nomeado pelo SHA-256. O Postgres
guarda só os metadados. Imagens de ~274 KB não justificam o banco, e o processo que as entrega lê do
disco.

```
firmware_images
  id, public_id, build_id (16 hex, único), sha256 (único), size_bytes, board_class, version,
  variant ('bench' | 'field'), notes, created_at, created_by, withdrawn_at, withdrawn_by

device_firmware                              1:1 com o device, criada com ele (trigger)
  device_id (PK), device_public_id, ota_enabled (padrão false), ota_changed_at, ota_changed_by

device_firmware_targets                      uma linha por alvo definido; a atual é a sem replaced_at
  id, device_id, image_id, attempt, allow_bench, set_at, set_by, replaced_at, replaced_by
```

Um alvo retirado (`withdrawn_at`) deixa de ser oferecido, e as imagens já instaladas não mudam. Os alvos
antigos ficam: uma imagem ruim que chegou a uma estação precisa ser rastreável.

**O4, O17. Nunca a frota toda.** O alvo é por device e manual; a única chamada que atinge vários é a
liberação de uma onda, uma de cada vez. Em duas camadas:

1. **Fase 1.** Todo device nasce com `ota_enabled = false`. Sem permissão ele não recebe oferta, mesmo com
   alvo. O admin habilita um a um.
2. **Fase 8.** Uma imagem, uma lista ordenada de **ondas**; a primeira é o canário. A seguinte só sai por
   ação do admin, depois de a anterior ficar `applied` por um tempo, e **para sozinha** se algum device
   rejeitar ou reverter. Ela usa as mesmas tabelas de alvo.

### Rollout em ondas (fase 8)

Schema V24: `firmware_rollouts`, `firmware_rollout_waves`, `firmware_rollout_devices`. Do
`firmware_service`, como o alvo.

- **Criar** não libera nada. Cada device entra em uma onda só, e em um rollout ativo só. As checagens são
  as do alvo de um device: imagem retirada, `bench` sem `allowBench`, classe declarada diferente (sem
  classe declarada, um aviso).
- **Liberar** é sempre do admin, a primeira onda inclusive. Define a imagem como alvo de cada device
  da onda pelo `set_firmware_target`, como o `PUT .../firmware-target`, e **não habilita o OTA**: o
  device sem permissão fica `disabled` e segura a onda seguinte até o admin habilitar.
- **Soak.** A onda seguinte só sai quando todo device das ondas liberadas roda a imagem há pelo menos
  `soakSeconds` (padrão 24 h, de 0 a 30 dias). O início conta da primeira vez que o device declarou o
  build depois da liberação da sua onda, pelo `device_telemetry` (capability interna
  `device.firmware_since`, do `device_service`). Sem esse início, o device conta como ainda no soak: a
  onda espera em vez de sair cedo. Não há atalho; para pular o soak, cria-se o rollout com `soakSeconds`
  0.
- **Para sozinho** quando um device liberado rejeita a tentativa atual do alvo (`fw_rej`), com o motivo
  `rejected by device <id> (<fw_rej>)`. Parado é final; os alvos já definidos ficam, e quem quiser os
  desfaz por device. O `stop` do admin faz o mesmo.
- **Termina** (`done`) quando a última onda saiu e todos os seus devices rodam a imagem; a última não
  espera o soak.
- **Saiu do rollout** (`left`): o admin trocou ou removeu o alvo do device à mão. Não segura nem conta.
- Parar e terminar são descobertos quando o rollout é lido ou liberado, e gravados nessa hora
  (`ended_by` = `firmware_service`). Não há tarefa em segundo plano.

Estados do device no rollout: `waiting` (onda não liberada), `left`, `disabled`, `pending`,
`downloading`, `soaking` (roda a imagem, há menos que o soak), `applied`, `rejected`.

**O15. Variante.** A de bancada (`bench`) traz comandos destrutivos (`rdws fault`, `img erase`). Não se
confia na atenção de quem escolhe: o servidor recusa definir um alvo `bench` sem `allowBench: true`, e a
linha do alvo guarda quem autorizou.

**O8.** A imagem é assinada na máquina que a compila. O servidor recebe um arquivo pronto e nunca a
chave. `scripts/fw_publish.py` (no repositório do firmware):

1. confere a assinatura com a chave pública;
2. lê build ID, versão, tamanho e classe da placa do próprio artefato;
3. copia para o volume com um nome temporário, renomeia para `<sha256>.bin` (**O19**) e chama a rota de
   registro. A cópia é por um container avulso com o volume montado, porque o `firmware_service` o monta
   só para leitura.

O servidor **não confia no script**: lê do próprio arquivo o SHA-256, o tamanho, a classe e o build ID
(a nota ELF na imagem), e recusa o que não for uma imagem do MCUboot íntegra. Conferido em 2026-11-25 nas
imagens da estação 12: o build ID lido do arquivo é o que a placa declara. Recusa também uma imagem
maior que a do `slot1` (O14). O upload não passa pelo gateway, porque ~274 KB em JSON pelo broker não
fazem sentido.

**O9.** A estação 12 recebe a variante de bancada até haver release.

### REST (admin)

| Rota | Efeito |
|---|---|
| `POST /firmware-images` | Registra uma imagem já copiada |
| `GET /firmware-images` | Lista |
| `POST /firmware-images/{id}/withdraw` | Deixa de oferecer |
| `PUT /devices/{id}/firmware-target` | Define o alvo (`allowBench` para bancada); `null` remove |
| `POST /devices/{id}/firmware-target/retry` | Nova tentativa depois de uma rejeição (O18) |
| `PUT /devices/{id}/firmware-ota` | Habilita ou desabilita (`ota_enabled`) |
| `GET /devices/{id}/firmware-status` | Imagem declarada, alvo, permissão e estado |
| `POST /firmware-rollouts` | Cria um rollout (imagem, ondas, `allowBench`, `soakSeconds`); nada sai |
| `GET /firmware-rollouts`, `GET /firmware-rollouts/{id}` | Rollouts; um, com o estado de cada device e quem segura a próxima onda |
| `POST /firmware-rollouts/{id}/release` | Libera a próxima onda |
| `POST /firmware-rollouts/{id}/stop` | Para; os alvos já definidos ficam |

Estado derivado do que a estação declara, nunca gravado à mão: `none` (sem alvo), `disabled` (com alvo,
sem permissão), `pending` (alvo diferente do declarado), `downloading`, `rejected` (o device declarou
rejeição deste alvo), `applied` (declara o build do alvo).

## 4. Entrega dos blocos (rdws_us)

**O2.** Um serviço novo, `firmware_service`, com seu processo e sua porta UDP (ex.: 5690; a 5685 já é o
relay de QA na VPS). Motivos para não usar a ingestão:

- o contexto libcoap não é seguro entre threads, e uma porta é um contexto;
- uma falha aqui não pode parar a coleta;
- no teto de memória da VPS, dá para limitar este processo à parte.

Contrato:

- `GET /fw` com Block2 (RFC 7959). O device não escolhe a imagem: o serviço entrega **o alvo do device
  autenticado pela PSK**. Sem alvo: `4.04`.
- `ETag` com o início do SHA-256. Se o alvo mudar no meio do download, o `ETag` muda, e o device
  recomeça do zero.
- Bloco de até 1024 bytes; o device pode pedir menos.
- A PSK é a mesma da ingestão, pela mesma capability, com o mesmo cache.
- Uma sessão por device. Memória e CPU ficam limitadas no `docker-compose`.
- No máximo N downloads simultâneos (configurável); os demais recebem `5.03` com `Max-Age`, e tentam no
  ciclo seguinte. Protege o servidor e a ingestão de uma onda inteira acordando junto (O17).

A porta é a **5690/udp**. O relay de QA (5691), o firewall da VPS e o compose de prod estão descritos no
`Plano_Deployment.md` (§2.2), e só entram quando uma estação fora da LAN precisar.

Como ficou (RDWS-244):

- O Block2 é tratado pelo serviço, sem estado: cada bloco é lido do arquivo. O modo de blocos da libcoap
  guardaria a imagem por sessão e responderia os seguintes sem perguntar, e um alvo trocado não mudaria
  o `ETag`. Retomar em qualquer bloco, em outra sessão, sai de graça.
- Baixa quem tem alvo atual, `ota_enabled` e imagem não retirada; qualquer outro caso é `4.04`, sem dizer
  qual. O alvo vale 5 s em cache: uma retirada ou um alvo novo valem no meio do download.
- 4 downloads simultâneos (`FIRMWARE_MAX_DOWNLOADS`). A vaga é de quem pediu um bloco nos últimos 30 s, e
  acaba no último bloco, que não ocupa vaga: a resposta dele pode se perder, e o device o pede de novo.
  Além do limite, `5.03` com `Max-Age: 3600`. Banco fora do ar: `5.03` com `Max-Age: 30`.
- `5.00` se o arquivo falta ou não tem o tamanho registrado. O `Size2` vai no bloco 0.
- A credencial é conferida a cada pedido: uma revogada perde o acesso numa sessão aberta.

### Tamanho do bloco e tempo

Medido na estação 12 em 2026-11-25 (RDWS-WE-016, `probe udp`, UDP sem DTLS na rede local): datagramas de
512 a **1400 bytes**, 20 de 20 inteiros em todos os tamanhos, com ida e volta de 131 a 172 ms. O maior
que a entrega precisa é de ~1100 (1024 + CoAP + DTLS): **bloco inicial de 1024 bytes**. O servidor aceita
menores, então nada fica congelado antes da medida com CoAP e DTLS, que é o primeiro teste da fase 4.

| Enlace | RTT | Download de ~275 KB (269 blocos) |
|---|---|---|
| Wi-Fi local | ~147 ms (medido com 1024 bytes) | 57,6 s só baixando (214 ms por bloco, fase 4a); 76,7 s gravando, apagando e relendo (280 blocos, fase 4d); 77,4 s no ciclo normal (283 blocos, fase 6) |
| NB-IoT | 1–3 s (suposto) | ~5–15 min; o dobro com 512 |

Com blocos de 512 seriam ~90 s no Wi-Fi. Acima de 512 bytes, o driver eswifi registra um
`Cannot allocate rx packet` por datagrama: ele reserva 1460 bytes para a leitura seguinte enquanto o
pacote anterior ainda ocupa a fila, e os 16 buffers de 128 bytes não chegam. A leitura é refeita, e nada
se perde. Com 24 buffers cabe (+1.248 bytes de RAM): entrou na fase 4a.

## 5. A oferta (contrato)

**O3.** O device que sabe atualizar declara isso no primeiro pacote do ciclo, junto do `fw_build`:

| Nome | Valor | Significado |
|---|---|---|
| `ota` | 1 | Versão do contrato que o device entende |
| `fw_class` | texto | Classe da placa (O7) |
| `fw_rej` | texto | `<build>/<tentativa>/<causa>` do que o device recusou, só enquanto houver (O5, O11, O18) |
| `ota_pct` | 0–100 | Progresso, só durante um download |

Se o alvo difere do `fw_build` declarado, e não é o `fw_rej`, o `2.04` traz:

```json
{"fw": {"build": "93037114844a9152", "size": 274124, "sha256": "…", "class": "ef76f59e-…", "port": 5690, "try": 1}}
```

`class` é o UUID da placa (O7). `try` é o número da tentativa (O18): sobe quando o admin pede uma nova, e
o device ignora a própria rejeição se o da oferta for maior que o da rejeição guardada.

- **Só para quem declara `ota`.** Um firmware antigo trataria esse corpo como uma config indecodável
  (um erro de log, sem outro efeito). Nenhum dos dois lados precisa atualizar ao mesmo tempo.
- **Config primeiro.** Quando a config também está atrasada, vai só a config, e a oferta no ciclo
  seguinte. O corpo continua cabendo em um PDU (o firmware não busca Block2 da resposta).
- O custo na ingestão é uma consulta a mais por ciclo, no mesmo lugar da config. Uma falha só atrasa a
  oferta, nunca o `2.04`.

Como ficou (RDWS-248):

- Quem decide é o `firmware_service`, pela capability interna `firmware.offer` (sem rota HTTP), com o que
  o pacote declarou: `fw_build`, `fw_class` e `fw_rej`. A ingestão não lê o banco nem conhece as regras.
- Sem cache: é uma chamada por device por ciclo, e só quando o pacote declara `ota` ≥ 1 e o `2.04` não
  leva config. O timeout é de 2 s, porque roda na thread do CoAP da ingestão; medido: com o
  `firmware_service` travado, o `2.04` sai em 2,0 s, sem oferta e com as leituras gravadas.
- Não há oferta sem alvo, sem permissão, com a imagem retirada, quando o device já roda o build, quando
  declara outra classe (sem classe declarada, o MCUboot decide) ou quando rejeitou esta tentativa.
- A porta anunciada vem de `FIRMWARE_OFFER_PORT` (padrão: a do serviço): é a que a estação vê, que no QA
  pelo relay da VPS será a 5691. O host é o mesmo da ingestão.
- A resposta com a oferta tem ~200 bytes: cabe num PDU.

## 6. O device (rdws_weather_node)

### Estados

```
 sem oferta ──oferta──▶ baixando ──completo──▶ verificando ──ok──▶ pendente ──reset──▶ em teste
                          │  ▲                    │                                     │
                     queda│  │retoma          SHA errado                        2.04 ─┬─┴─ revert
                          └──┘                    ▼                          confirmada │
                                              rejeitada ◀─────────────────────────────── rejeitada
```

- **Baixar:** no fim do ciclo, depois dos dados. Fecha a sessão da ingestão, abre outra com o
  `firmware_service` e pede um bloco por vez (até 1024 bytes), gravando direto no `slot1`: a imagem
  nunca fica inteira na RAM. Numa rede boa, todos os blocos saem na mesma sessão; só se divide em mais
  ciclos se algo interromper (rede, energia, edge trigger ou o limite da O10). Uma oferta igual à que
  já está em andamento continua; outra recomeça.
- **Retomar:** o ponto é salvo a cada setor (4 KB) em `settings`. Uma queda perde no máximo 4 KB.
  Contrato na O13. Só um ciclo **com dados** recebe a oferta (sem pacote não há declaração), então a
  retomada vem no envio seguinte; o de um edge trigger sempre tem dados.
- **Verificar:** SHA-256 do `slot1` inteiro contra o da oferta, antes de pedir o teste. O MCUboot
  confere a assinatura e a classe de novo no boot.
- **Trocar:** grava em `settings` qual build está pendente, marca o teste e reinicia.

**O6.** Enquanto baixa, o device continua amostrando, e o armazenamento grava no mesmo chip. Um edge
trigger **interrompe** o download entre dois blocos e envia os dados; o download retoma no ciclo
seguinte. Num enlace lento isso é essencial: ninguém espera 15 min por um alerta de geada. O reset é
imediato depois da verificação, porque os registros já estão na flash e a perda máxima é uma amostra,
no swap (~20 s medidos; ~25 s na fase 6).

**O10. Limite por ciclo.** `CONFIG_RDWS_OTA_MAX_S`, o tempo máximo de download por ciclo de envio
(0 = sem limite). No Wi-Fi, 0: o download dura cerca de um minuto. No NB-IoT, os 5 a 15 min estimados
seriam o rádio ligado sem pausa, o que pesa na bateria e prende o ciclo. Com um limite de 3 min, por
exemplo, 15 min viram 5 ciclos, e a atualização leva 5 envios horários. Ao atingir o limite, o device
para entre dois blocos, salva o cursor e retoma no ciclo seguinte, como numa queda de rede. Não é
rejeição. O valor do NB-IoT sai de uma medição, quando esse enlace existir.

**O13. Contrato da retomada.**

- O ponto salvo é sempre um **limite de setor** (4 KB), e cobre só bytes já gravados e relidos.
- Ordem: apaga o setor, grava, relê e confere, e **só então** salva o ponto.
- Na retomada, tudo a partir do ponto é apagado de novo antes de ser gravado.
- A escrita usa a API de partição, e não o `stream_flash` (decidido na fase 4c, RDWS-WE-024): os blocos
  já chegam com 1024 bytes alinhados ao setor, então o setor é apagado quando o primeiro bloco dele
  chega, sem buffer a mais na RAM e sem ponto no meio de um setor. O `stream_flash`, ao carregar o
  progresso, consideraria apagado o resto do setor do último byte salvo.
- Testes com queda **durante o apagar, durante o gravar, e logo antes e logo depois de salvar o ponto**.

**O14. Tamanho antes de começar.** O device recusa uma oferta com `size` zero ou maior que o `slot1` **menos
o trailer do MCUboot**, e calcula `offset + tamanho` sem estouro de 32 bits. O limite vem da partição do
devicetree, nunca da oferta. A escrita usa só a API de partição, que também recusa, e o limite do
`slot1` é o último antes do LittleFS.

**O16. Acesso à QSPI.** O driver do Zephyr serializa cada operação com uma trava, então escrita no `slot1`,
LittleFS e leitura para envio não se misturam. O que resta é **não segurar a trava por muito tempo**:

- o OTA apaga um setor de 4 KB por vez, nunca blocos maiores (`img erase`, da bancada, é a exceção);
- o `slot1` e o LittleFS são partições separadas, então uma não corrompe a outra;
- a ordem é: o envio dos dados e as gravações do `storage` têm prioridade; o download acontece no fim do
  ciclo e cede entre blocos (O6).

**O20. Alvo que muda.** Uma oferta de outro build, tamanho ou SHA-256 descarta a transferência anterior: o
ponto salvo é apagado antes de gravar o primeiro bloco novo. Se a imagem é retirada, o servidor responde
`4.04`: o device larga o ciclo e a parcial fica no `slot1`, sem efeito, até a próxima oferta.

**O11. Confirmação e o que a volta significa.** Só um `2.04` de um pacote com amostra da própria imagem
confirma (RDWS-WE-012). Confirmar só localmente foi considerado e **descartado**: uma imagem que quebre o
Wi-Fi ou o DTLS está perfeita por dentro e, confirmada, não pode mais ser consertada pela rede. É a única
falha que o OTA não pode deixar passar.

O custo é o caso inverso: uma imagem boa numa rede fora do ar. Por isso:

- o prazo passa de 3 h para **24 h**. Enquanto espera, a estação amostra e guarda normalmente;
- a volta só **rejeita** quando há prova de falha da imagem. Sem prova, é inconclusiva, e vale uma segunda
  tentativa:

| O que houve | Como o device sabe | Efeito |
|---|---|---|
| Crash ou travamento em teste | Marca deixada no registrador de backup pelo tratador de falha; `reset_reason` de watchdog | Rejeitada |
| Classe ou assinatura recusada pelo MCUboot | Nunca rodou: a marca "rodou" não foi gravada | Rejeitada |
| SHA-256 errado | Conferência antes do teste | Rejeitada |
| Prazo sem `2.04` | Gravado antes do reset | Inconclusiva |
| Queda de energia ou reset em teste | Nenhuma das acima | Inconclusiva |

Duas voltas inconclusivas do mesmo build rejeitam. A contagem é por build, zera ao confirmar e fica em
`settings`. A marca fica no registrador reservado ao boot (`BKP_REG_BOOT`), porque o registro de falha em
RAM pode estar em outro endereço na imagem antiga. Numa queda de energia o registrador se perde, o que
cai na linha certa: inconclusiva.

**O5. Laço de rollback.** Sem cuidado: o alvo entra, falha no teste, reverte; o device declara o build
antigo, o servidor reoferece, e o ciclo se repete gastando rádio e flash. O que encerra isso:

1. Antes de reiniciar, o device grava `pendente = build do alvo`.
2. No boot, se roda outro build e não está em teste, o pendente voltou, e a O11 decide: rejeitado, ou
   inconclusivo (nova tentativa).
3. O rejeitado vai em `fw_rej`, e o device **não baixa** de novo esse build.
4. O servidor não o oferece e mostra `rejected`. Mudar o alvo para outro build volta a oferecer, e uma
   **nova tentativa do mesmo build** é uma ação do admin (O18).

Uma queda no download **não** é rejeição.

### Orçamento

- RAM: o build com MCUboot usa 69,3 KB de 96 KB depois da fase 4 (era 67,4 KB; medido em 2026-12-01).
  O bloco fica no `response_buf` já existente; a oferta tem um buffer de 512 bytes. Pilha do `uplink`:
  pico de 2336 de 4096 bytes, com o download.
- Watchdog: o download alimenta o canal do `uplink` a cada bloco. Apagar um setor não passa de 1 s.
- Flash: a aplicação tem 286 KB do limite de 874 KB do slot. A escrita apaga um setor de 4 KB por vez,
  só dentro do `slot1`. O `settings` fica em outra partição, na flash interna.

### Falhas previstas

| Situação | Efeito |
|---|---|
| Rede cai no meio | Retoma do cursor no ciclo seguinte |
| Energia cai no meio | Idem, do último cursor salvo; o slot0 não é tocado |
| Limite de tempo do ciclo (O10) | Retoma do cursor no ciclo seguinte |
| Servidor sem a imagem (`4.04`) | Desiste do ciclo; tenta no próximo |
| Servidor cheio (`5.03`) | Desiste do ciclo (registra o `Max-Age`); tenta no próximo |
| Alvo trocado no meio (outro ETag) | Para; a próxima oferta decide (outra imagem recomeça, O20) |
| Pedido de uplink no meio (edge trigger, botão) | Para entre dois blocos, os dados vão; retoma no ciclo seguinte (O6) |
| Tamanho maior que o permitido (O14) | Oferta recusada, sem baixar |
| SHA-256 errado | Rejeitada |
| Assinatura ou classe errada | MCUboot recusa; o device volta na mesma imagem e a marca rejeitada |
| Imagem trava | Rollback (RDWS-WE-012); rejeitada |
| Imagem sem rede, ou queda de energia em teste | Rollback; inconclusiva, uma segunda tentativa (O11) |
| Queda de energia no swap | MCUboot termina ao religar (validado) |
| Config nova recusada pela imagem nova | `cfg_rej`, já existente; não é rollback |

## 7. Placa errada

**O7.** A assinatura garante a origem, não a placa. Uma imagem da L4S5 assinada com a mesma chave
passaria pela validação e, no melhor caso, travaria e reverteria.

- **No device:** compara a classe da oferta (`class`) com a sua antes de baixar.
- **No servidor:** recusa um alvo cuja `board_class` difere da declarada em `fw_class`.
- **No MCUboot:** `MCUBOOT_UUID_CID` confere a classe gravada na imagem (`imgtool --cid`). É a única
  defesa que não depende de os outros dois estarem certos, e só entra com o bootloader regravado por
  cabo. A estação 12 ainda está ao alcance. O port do Zephyr declara a conferência mas não a implementa
  (o build não liga, visto em 2026-11-25): as funções vêm de um módulo nosso, compilado só no MCUboot.
  Uma imagem sem a classe passa a ser recusada, **inclusive a que já está no slot0**, então bootloader e
  aplicação são regravados juntos.

## 8. Segurança

- A chave de assinatura nunca vai para o servidor nem para o repositório. A de desenvolvimento assina
  só placas de bancada; a de produção fica em secret de CI.
- Servidor comprometido: o atacante pode **negar** atualizações, ou oferecer uma imagem **antiga**
  legítima. Não consegue instalar uma que a chave não assinou.
- **O12, downgrade: feita em 2026-12-01 (RDWS-WE-029).** O MCUboot (as duas placas) compara o contador de
  segurança da imagem nova com o da imagem do slot0 e recusa um menor, ou nenhum: apaga o `slot1` e segue
  na atual. Igual ou maior passa. A conferência é por software, sem estado fora das imagens, e só vale
  no swap de teste ou permanente; a reversão não passa por ela. O contador vem do arquivo
  `SECURITY_COUNTER` do firmware e só sobe quando as imagens anteriores não podem mais ser instaladas
  (uma correção de segurança). Um slot0 sem contador aceita qualquer imagem: vale só nas estações cujo
  bootloader foi gravado por cabo depois dela (a 12, em 2026-12-01). Testado na bancada: menor e sem
  contador recusados, igual aceito e confirmado, reversão para um contador menor intacta.
- Três propriedades distintas, com mecanismos distintos: **autenticidade** (ECDSA-P256, MCUboot),
  **integridade** (SHA-256) e **autorização da entrega** (PSK por device). Nenhuma substitui a outra.
- `GET /fw` só entrega o alvo do device autenticado: um device não lista nem baixa outras imagens.
- O volume de imagens é só leitura para o `firmware_service`.

## 9. Fases

Cada uma com entrega testada e commit próprio, no padrão do projeto. As de servidor não tocam na
estação; as de firmware são testadas contra um servidor de bancada antes do QA.

| Fase | Onde | Entrega | Pronto quando |
|---|---|---|---|
| **0** ✅ | firmware | Datagrama de ~1100 bytes pelo eswifi; classe da placa no MCUboot (O7) | Feita em 2026-11-25 (RDWS-WE-016): 1400 bytes inteiros; imagem de outra classe, ou sem classe, recusada |
| **1** ✅ | rdws_us e firmware (`fw_publish.py`) | Tabelas, registro, alvo, permissão, REST, estado derivado | Feita em 2026-11-25 (RDWS-241, RDWS-WE-018): no QA, duas imagens publicadas e, na estação 12, `none` → `applied` → `disabled` → `pending` → `none`; `bench` sem `allowBench` recusado |
| **2** ✅ | rdws_us | `firmware_service` (GET com Block2, PSK, ETag) | Feita em 2026-11-27 (RDWS-244): no QA, dois devices baixaram cada um a sua imagem, ao mesmo tempo, com o SHA-256 do registro, em ~1,3 s pela LAN; sem alvo ou sem permissão, `4.04`; nenhum atraso visível na ingestão |
| **3** ✅ | rdws_us | Oferta no `2.04` | Feita em 2026-11-27 (RDWS-248): no QA, com pacotes montados à mão, sem `ota` nenhuma oferta; com `ota` a oferta do alvo; `fw_rej` a suprime e um `retry` a traz de volta com `try` 2 |
| **4** ✅ | firmware | Download, retomada, verificação (sem reiniciar) | Feita em 2026-12-01 (RDWS-WE-022 a 025): blocos de 1024 com CoAP e DTLS (4a); oferta e retomada em `native_sim` (4b); na estação 12, cortes durante o apagar, o gravar, e antes e depois de salvar o ponto, e um corte de energia de verdade, todos retomados e verificados; byte corrompido recusado; LittleFS sem buracos (4c); no QA, a oferta no ciclo, outro alvo, `4.04`, interrupção pelo uplink, SHA errado em `fw_rej`, OTA desligado (4d). O `5.03` não foi provocado |
| **5** ✅ | firmware | Pedido de teste automático, causas da volta (O11), nova tentativa (O18), prazo de 24 h, `ota_pct` | Feita em 2026-12-03 (RDWS-WE-033 e 034): causas e lógica da volta em `native_sim` (5a); na estação 12, com o QA servindo as imagens: pedido de teste depois da verificação e confirmação pelo `2.04` com a marca e o progresso limpos; crash em teste (`rdws fault div0`) e travamento (`irqlock`, pelo watchdog) rejeitados como `crash`; imagem recusada pelo MCUboot (sem contador de segurança, apagada pela proteção contra downgrade) rejeitada como `boot`; corte de energia em teste e prazo sem `2.04` (imagem de bancada sem confirmação, prazo de 5 min), cada um duas vezes: inconclusivo, nova tentativa e, na segunda volta, `twice`; um corte de energia da imagem anterior enquanto espera a nova tentativa não conta como outra volta; a causa `sha` já fora provocada na 4d; o rejeitado vai em `fw_rej` e não é baixado de novo até um `retry` (5b) |
| **6** ✅ | os dois | Ponta a ponta na estação 12 | Feita em 2026-12-04 (RDWS-263), na bancada com o QA, sem nenhum comando na estação além do botão de uplink: publicar, alvo e permissão pelo admin; A → B no ciclo horário (oferta 54 min depois do alvo, download de 77,4 s, verificação de 0,5 s, swap de ~25 s, confirmação no uplink 96 s depois do boot); B → A com o cabo puxado no meio do download, retomado do ponto salvo (143360 bytes) no uplink seguinte, com `ota_pct` 49 no `device_telemetry`; imagem sem contador de segurança apagada pelo MCUboot, rejeitada como `boot` e não oferecida de novo; `firmware-status` `pending` → `applied` e `rejected`; nenhuma leitura perdida |
| **7** ✅ | rdws_us | Painel: versão, alvo, estado e rejeições por device | Feita em 2026-12-04 (RDWS-265): tabelas "Firmware (OTA)" e "Firmware rejections" na linha Device Health do Farm Overview, com as regras de estado do `firmware-status`; num Grafana local com um device em cada estado; no QA, a estação 12 em `rejected`, `none`, `applied` e `disabled`, igual ao `firmware-status` a cada passo, e a rejeição `boot` da fase 6 na tabela de rejeições |
| **8** ✅ | rdws_us | Ondas de rollout (O17) | Feita em 2026-12-07 (RDWS-278), no QA, com a estação 12 lá fora e um device simulado na onda 2, soak de 600 s: a estação passou de `pending` a `soaking` (fim do soak 600 s depois da primeira declaração da imagem) e a `applied`; liberar a onda 2 deu `409` antes do fim do soak e saiu depois, com o simulado `disabled`; device em outro rollout ativo recusado; parada pelo admin; um rollout da imagem sem contador de segurança parou sozinho na rejeição `boot` da estação (`ended_by` `firmware_service`), e liberar depois disso deu `409` |

Fases 1 a 3 e 0, 4 podem andar em paralelo. A 5 depende da 4, a 6 depende das demais, e a 8 não bloqueia
nenhuma: com poucas estações, a permissão por device basta.

### Fora deste plano

Atualização diferencial (fase posterior, pensada para NB-IoT), CI de release com chave de produção,
atualização do próprio MCUboot.

### Visto na fase 8

- **Config pendente atrasa a oferta.** A config vai no `2.04` antes da oferta, uma por ciclo: depois de
  mudar a config, só liberar a onda quando o `device-config` estiver `applied`. Mudar o intervalo para
  300 s no teste valeu já no ciclo seguinte.
- **O painel e o rollout dizem coisas diferentes, e as duas certas.** O "Firmware (OTA)" mostra
  `applied` quando a estação roda o build do alvo; no rollout ela fica `soaking` até o fim do soak.
- **Uma rejeição antiga da mesma imagem vale para o alvo novo.** Liberar cria o alvo com a tentativa 1;
  se a estação ainda declara `fw_rej` dessa imagem na tentativa 1, o rollout para já na resposta da
  liberação, sem download. No QA o `fw_rej` da fase 6 já tinha sido limpo; conferir no
  `firmware-status` antes de repetir um teste de rejeição.
- O Bruno grava o `rolloutId` de cada criação: um `409` de criação não o muda, um `201` sim.

### Visto na fase 6, para as seguintes

Linha do tempo medida na estação 12 (Wi-Fi, ciclo horário pela config do backend, 2026-12-04):

| Etapa | Tempo |
|---|---|
| Alvo definido → oferta | Até o próximo uplink: 54 min neste caso, no máximo o intervalo (1 h) |
| Dados do ciclo → início do download | ~4 s |
| Download de 288783 bytes | 77,4 s; a metade restante, depois de um corte, em 39,3 s |
| Verificação (SHA-256 do `slot1`) | 0,5 s |
| Swap pelo MCUboot, estação parada | ~25 s |
| Boot → uplink da imagem em teste → confirmada | 66 a 96 s |
| Oferta → confirmada | ~3,5 min |

- Uma retomada depois de um corte de energia espera o **próximo uplink**, como diz a §6: depois de um
  boot normal a estação espera o intervalo inteiro. Só a imagem em teste adianta o uplink, para receber o
  `2.04` que a confirma. Um botão ou um edge trigger também traz a retomada.
- O `ota_pct` só chega ao servidor quando o download atravessa ciclos: o diag sai no começo do ciclo, antes
  do download. Um download feito num ciclo só nunca aparece em `percent`.
- Nenhuma leitura se perdeu nos swaps nem no corte: as janelas seguem o relógio, e a interrompida só fica
  mais curta. O arquivo aberto (`cur.rec`) sobrevive ao reboot.
- O intervalo da config do backend (3600 s) vale por cima do `bench.conf` (300 s): na bancada, a oferta
  também espera o ciclo horário.

### Visto na fase 5, para as seguintes

- Na bancada, um reboot qualquer depois de uma nova tentativa era julgado como outra volta. A troca
  guarda agora se foi pedida e ainda não julgada (`trying`), e só essa é julgada (RDWS-WE-034).
- Imagens com versões diferentes da estrutura salva em `settings` descartam os registros uma da outra
  (`ota/state`, `ota/swap`); na bancada, as imagens de teste foram refeitas do mesmo código da imagem de
  partida. Em campo, uma mudança futura dessas estruturas perde o julgamento da troca que a trouxe: a
  mudança precisa ler também a versão anterior.
- O travamento comum (`rdws fault hang`) demora mais que a confirmação (watchdog de 120 s contra ~60 s
  até o `2.04`); para o teste usou-se o `irqlock`.
- O `ota_pct` aparece no diag durante o download, mas não foi conferido no `device_telemetry` do QA:
  fica para a fase 6.

### Visto na fase 4, para as seguintes

- Um reset da MCU no meio de um apagar (watchdog, crash) deixa a QSPI ocupada, e o MCUboot dá um
  `abort()` no boot seguinte; o watchdog reinicia e o segundo boot é normal, mas conta como boot falho.
  Um corte de energia não provoca isso. Visto com o `rdws ota cut erase` (RDWS-WE-024).
- O handshake com o `firmware_service` logo depois da sessão da ingestão ficou sem resposta
  (31 s) duas vezes na fase 4c; o download tenta mais uma vez depois de 2 s (RDWS-WE-025).

## 10. Riscos

| Risco | Probabilidade | O que reduz |
|---|---|---|
| Eswifi não entrega 1100 bytes com DTLS | Baixa | Medido sem DTLS até 1400 (fase 0); se falhar com DTLS, 512, pouco mais do dobro do tempo |
| Download longo bloqueia o ciclo ou gasta bateria | Alta em NB-IoT | O6: cede entre blocos ao edge trigger; O10: limite por ciclo |
| Laço de rollback | Certa sem O5 | O5, testada na fase 5 |
| Imagem boa rejeitada por falta de rede | Média | O11: volta inconclusiva tem segunda tentativa, prazo de 24 h, e nova tentativa do admin (O18) |
| Imagem que quebra a rede é confirmada | Baixa, sem conserto remoto | O11: só um `2.04` confirma |
| Retomada no meio de um setor corrompe a imagem | Alta sem O13 | O13: ponto em limite de setor; e o SHA-256 antes do teste |
| Escrita fora do `slot1` apaga registros | Baixa, grave | O14 e só a API de partição do Zephyr; testado na fase 4c |
| Frota inteira atualizada com uma imagem ruim | Baixa | O17: permissão por device, ondas, downloads limitados |
| Downgrade para uma imagem antiga legítima | Baixa | O12, feita; só nas estações com o bootloader novo |
| Perder a chave de produção | Baixa, grave | Backup; o MCUboot aceita mais de uma chave pública, o que permite trocar com antecedência |
| Porta nova exposta | Baixa | PSK por device, limite por IP, relay sem conhecer a PSK |
