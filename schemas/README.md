# Schemas dos pedidos (JSON Schema draft-07)

Gerados a partir do código, para outros clientes da API (como o `rdws_web`) reusarem a validação.
**Não edite à mão**: mude o schema no C++ (`src/service_broker/schemas/` ou
`src/shared/service/DeviceConfigSchemas.h`), compile e rode, na raiz do repositório:

```bash
build-debug/src/service_broker/export_schemas schemas
```

Se um schema mudar sem isso, o teste `SchemaExport.CommittedFilesAreUpToDate` falha. Se um schema
deixar de existir, apague o arquivo dele.

| Arquivo | O que valida |
|---|---|
| `<capability>.json` | O corpo do pedido, no gateway (`farm.create.json`: `POST /farms`) |
| `weather_station_config.json` | A config de uma `weather_station` real, **depois** do merge do `PATCH` |

Passar no schema não garante que o pedido seja aceito. Os serviços conferem depois o que depende do
banco ou de outros campos: se o fuso e o registro pai existem, o formato de `installation_date`, os
sensores de `onboard[]` e os `triggers[]` contra a janela de agregação. Os schemas também não listam
os valores aceitos em `type` e `status`, que são enums do banco (`db/migrations`).
