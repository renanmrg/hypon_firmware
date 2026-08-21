# CLAUDE.md

Firmware customizado para dongle Wi-Fi de inversor solar Hypontech. Substitui o
firmware de fábrica (que publicava na HYPON.Cloud) por um que lê o inversor via
Modbus RTU e publica numa API própria.

---

## Contexto rápido

- **Alvo:** ESP32-SOLO-1 (chip ESP32-S0WD, **single core**, 4 MB flash DIO 40 MHz)
- **Placa:** dongle Hypontech PCB `PIEX-0009-09`, marca Leverus, P/N `EESW-A404-00`
- **ESP-IDF:** v5.5.2
- **Inversor:** Hypontech HPS-3000~6000 Pro Series (monofásico, grid-tie, 2 MPPTs)
- **Barramento:** Modbus RTU sobre RS485, 9600 8N1, FC03

---

## ⚠️ Regras que não podem ser quebradas

Estas são conclusões de engenharia reversa em bancada. Violar qualquer uma delas
quebra o firmware de formas difíceis de diagnosticar.

### 1. Build single core, obrigatório

`CONFIG_FREERTOS_UNICORE=y`. O SOLO-1 tem um núcleo só; com build dual-core o
chip não boota. Junto com isso: flash 4 MB, modo DIO.

### 2. O TX do RS485 é o **GPIO17**, não o GPIO2

Isto é contraintuitivo e custou uma sessão inteira de bancada. O mapeamento
correto:

| Sinal | GPIO | Observação |
|---|---|---|
| RS485 TX (DI) | **17** | também comanda a direção, via transistor |
| RS485 RX (RO) | **16** | |
| — | **2** | **mesmo nó elétrico do TX; manter em alta impedância** |
| Watchdog WDI | 15 | SGM706 (removido durante desenvolvimento) |
| LED | 32 | |
| Botão / pad DEBUG | 33 | pull-up interno, ativo baixo |

**GPIO2 e GPIO17 estão em curto na placa.** Se o firmware configurar o GPIO2 como
saída (ou o `gpio_reset_pin` deixar um pull-up), ele grampeia a linha de dados e
o transceptor transmite um nível plano — a linha A/B chaveia, mas sem dados.
O sintoma é o decoder UART reportar *break* e o escravo nunca responder.

Sempre deixar o GPIO2 assim:

```c
gpio_reset_pin(GPIO_NUM_2);
gpio_set_direction(GPIO_NUM_2, GPIO_MODE_INPUT);
gpio_set_pull_mode(GPIO_NUM_2, GPIO_FLOATING);
gpio_pullup_dis(GPIO_NUM_2);
gpio_pulldown_dis(GPIO_NUM_2);
```

### 3. Não controlar DE/RE por firmware

O transceptor é um **TP8485E** (3PEAK, pinout padrão 75176), mas a placa **deriva
a direção do próprio sinal de TX** através de um transistor. Não existe GPIO de
direção para acionar.

Consequência: **não usar** `uart_set_mode(UART_MODE_RS485_HALF_DUPLEX)` nem
mapear RTS. A UART é configurada como serial comum:

```c
uart_set_pin(UART_NUM_1, GPIO_NUM_17, GPIO_NUM_16,
             UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
```

### 4. Endereços Modbus são literais

A Hypontech **não** usa a convenção Modicon. O registrador "30045" vai no fio como
`0x755D`, no banco de **Holding Registers**, lido com **FC03**.

Não subtrair 30001, não converter para offset, não usar FC04.

### 5. `esp_wifi_set_storage(WIFI_STORAGE_RAM)` é obrigatório

O driver Wi-Fi do ESP-IDF persiste credenciais na NVS por conta própria, num
namespace separado. Sem essa chamada, apagar as credenciais do namespace
`wifi_cfg` não adianta: o driver reconecta sozinho usando a cópia dele no boot
seguinte.

```c
ESP_ERROR_CHECK(esp_wifi_init(&cfg));
ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));   // sempre
```

### 6. Watchdog externo (SGM706)

Supervisor com timeout de ~1,6 s no **GPIO15**. Se o CI estiver soldado e o
firmware não alternar o nível desse pino, o dongle reinicia em loop.

Durante o desenvolvimento o CI foi **fisicamente removido** da placa. Se for
soldado de volta, é obrigatório criar a task de toggle **antes de qualquer outra
inicialização** no `app_main()`.

O mesmo watchdog é a causa dos resets espúrios durante a gravação por esptool —
em modo download ninguém alimenta o WDI.

---

## Estrutura

```
main/
├── CMakeLists.txt
├── main.c            app_main, cria as tasks
├── config.h          credenciais, endpoint, intervalos, GPIOs
├── modbus.c/.h       transporte Modbus RTU (genérico)
├── inverter.c/.h     semântica Hypontech (endereços, escalas, struct)
├── wifi.c/.h         conexão, backoff, detecção de senha errada
├── provisioning.c/.h SoftAP + página web + botão de reset
├── publisher.c/.h    POST HTTP com JSON
└── ota.c/.h          OTA por manifesto (escrito, não integrado)
partitions.csv
```

**A separação `modbus.c` / `inverter.c` é intencional.** O primeiro é transporte
puro (frame, CRC, timeout, retry); o segundo é específico da Hypontech. Para
suportar outro fabricante, troca-se só o segundo.

### Tasks

```
modbus_task   prio 5   lê o inversor a cada 10 s
publish_task  prio 4   POST a cada 60 s (stack 8192 — o cliente HTTP é pesado)
led_task      prio 2   indica o estado no GPIO32
button_task   prio 3   monitora o GPIO33
```

A `modbus_task` roda **independente da rede**: se o Wi-Fi cair, a leitura
continua e só a publicação para.

---

## Build e gravação

```powershell
idf.py set-target esp32
idf.py build
idf.py -p COM5 flash monitor
```

### Sequência física de gravação

1. Capacitor de 10 µF entre EN e GND (reduz resets durante a transferência)
2. Jumper GPIO0 → GND
3. **Power cycle** — sem EN acessível não há auto-reset
4. Confirmação de que entrou em modo download: **o LED verde não acende**
5. Gravar
6. Remover o jumper, power cycle de novo

Se der `Invalid head of packet` ou `The chip stopped responding`, quase sempre é
o power cycle que não pegou, ou o watchdog (se o SGM706 estiver soldado).

Fallback mais tolerante:

```powershell
esptool --port COM5 --baud 115200 --before no_reset --after no_reset --no-stub `
  write_flash 0x1000 build/bootloader/bootloader.bin `
  0x8000 build/partition_table/partition-table.bin `
  0x10000 build/hypon_test.bin
```

No IDF 5.x, as flags `--before` / `--after` do `idf.py` vêm **depois** do
subcomando: `idf.py -p COM5 flash --before no_reset`.

### menuconfig — o que precisa estar marcado

- `FreeRTOS → Kernel → Run FreeRTOS only on first core`
- `Serial flasher config → Flash size → 4 MB`
- `Serial flasher config → Flash SPI mode → DIO`
- `Partition Table → Custom partition table CSV → partitions.csv`
- `ESP-TLS → Enable trusted root certificate bundle` (para o OTA, Let's Encrypt)
- `Bootloader config → Enable app rollback support` (para o OTA)

---

## Registradores usados

Documento de referência: *Hypontech Modbus Protocol V2.1*. Ele é escopado para a
linha storage (HES/HHS/HHT/HBS/HBT), mas os registradores de monitoramento se
aplicam à linha Pro grid-tie.

| Endereço | Conteúdo | Tipo | Escala |
|---|---|---|---|
| 30010 | Fabricante | ASCII, 8 regs | — |
| 30018 | Modelo | ASCII, 8 regs | — |
| 30026 | Serial | ASCII, 8 regs | — |
| 30045 | Safety type | U16 | 9 = ABNT NBR 16149 |
| 30100 | P ativa | S32 | W |
| 30102 | S aparente | S32 | VA |
| 30104 | Q reativa | S32 | VAR |
| 30115 | Estado | U16 | 0=Wait 1=Normal 2=Fault |
| 30117 | Código de falha | U16 | 0 = sem falha |
| 30118 | Código de aviso | U16 | 0 = sem aviso |
| 30119/30120 | PV1 tensão/corrente | U16 | 0,1 V / 0,1 A |
| 30121/30122 | PV2 tensão/corrente | U16 | 0,1 V / 0,1 A |
| 30131/30132 | Rede R tensão/corrente | U16 | 0,1 V / 0,1 A |
| 30140 | Frequência | U16 | 0,01 Hz |
| 30154 | Energia total | Float32 | kWh |

A leitura é feita **em blocos contíguos**, não registrador a registrador — cinco
requisições por ciclo em vez de quinze.

Registradores de bateria (30161–30268) e EMS (40900+) **não se aplicam** — o
inversor não tem bateria.

### ⚠️ Endianness ainda não validado contra hardware real

`INV_WORD_ORDER` está em `MB_WORD_HIGH_FIRST`, validado **apenas contra o
emulador**. Contra o inversor real: se as potências vierem absurdas (ex.:
163840000 W) ou a energia total vier gigante, trocar para `MB_WORD_LOW_FIRST`.

Vale notar que outro projeto do mesmo autor, com sensor de vazão, usa a
convenção **oposta** — isso varia por fabricante.

---

## Emulador para desenvolvimento

`hypon_slave_v2.py` — escravo Modbus RTU em Python com `pymodbus` 3.15, expondo
os endereços literais da Hypontech.

```powershell
python hypon_slave_v2.py COM15
```

Duas armadilhas do pymodbus 3.15 que já foram resolvidas e não devem ser
reintroduzidas:

- **Usar `ModbusSequentialDataBlock`, não `ModbusSparseDataBlock`.** Na 3.15 o
  sparse virou wrapper de compatibilidade que cria um bloco por endereço; leitura
  de faixa não atravessa blocos e retorna exceção 0x02 (Illegal Data Address).
- **Passar `BASE + 1` ao criar o bloco.** O construtor subtrai 1 internamente
  (`SimData(address - 1, ...)`), assumindo convenção 1-based. Sem o ajuste, todos
  os valores saem deslocados em um registrador.

A faixa alocada precisa ser **contígua**: um buraco no meio faz a leitura de bloco
falhar inteira.

O Node-RED com `@krakul/node-red-modbus-rtu-slave` **não serve** para este
projeto — ele segue a convenção Modicon e não alcança endereços acima de 49999.

---

## Payload publicado

`POST /api/v1/inverter/readings`, header `X-API-Key`, a cada 60 s.

```json
{
  "device":   { "mac": "...", "fw": "0.1.0", "uptime_s": 61, "rssi": -50 },
  "inverter": { "manufacturer": "...", "model": "...", "serial": "...",
                "modbus_addr": 1, "safety_type": 9 },
  "readings": [ { "state": 1, "power_active_w": 2500, "pv": [...],
                  "grid": {...}, "energy_total_kwh": 1234.5 } ]
}
```

- **`readings` é array de propósito**, hoje com 1 elemento. Preparado para
  bufferização durante quedas de rede, sem quebrar o backend.
- **Sem campo `ts`** — o backend carimba na chegada. Quando o SNTP entrar, basta
  incluir o campo; o backend já aceita ambos.
- **Escala aplicada no firmware.** O backend recebe `380.0`, não `3800`.
- JSON montado com `snprintf` em buffer estático — sem cJSON, para poupar RAM.

---

## Provisioning

- Sem credenciais na NVS → sobe SoftAP **aberto** `RTM-XXXXXX` (últimos 3 bytes
  do MAC), página em `http://192.168.4.1` com scan de redes
- Botão no GPIO33 segurado por 10 s → apaga credenciais e reinicia
- 15 falhas de autenticação consecutivas (motivos 2, 15, 202, 204) → assume senha
  errada, apaga credenciais e reinicia
- O AP sobe em modo **APSTA**, não AP puro — em AP puro o scan de redes não
  funciona

LED no GPIO32: pisca rápido em modo AP, devagar sem rede, fixo quando tudo OK.

---

## Diagnóstico de problemas conhecidos

| Sintoma | Causa provável |
|---|---|
| Linha A/B chaveia mas sem dados; decoder reporta *break* | GPIO2 configurado como saída, grampeando o TX |
| Reset a cada ~1,5 s | SGM706 soldado sem a task de watchdog |
| `Invalid head of packet` na gravação | power cycle não pegou, ou watchdog ativo |
| Escravo responde `00 00` | endereço/banco errado, ou emulador com furo na faixa |
| Exceção 0x02 | leitura de bloco atravessando endereço inexistente |
| Potência absurda (ex.: 163840000 W) | `INV_WORD_ORDER` invertido |
| Dongle reconecta sozinho após apagar credenciais | falta `esp_wifi_set_storage(WIFI_STORAGE_RAM)` |
| Chip não boota | build dual-core |

---

## Pendências

1. **Testar contra o inversor real** — validar endianness e confirmar que os
   registradores do documento V2.1 existem na linha Pro
2. Soldar o SGM706 de volta e ativar a task de watchdog no GPIO15
3. Integrar o OTA (`ota.c` já escrito, testado só parcialmente)
4. Chave de API por dispositivo — hoje é única e hardcoded no `config.h`
5. SNTP para timestamp no dispositivo (hoje o backend carimba)
6. Buffer de leituras para não perder dados durante quedas de rede

---

## Convenções

- Comentários e logs em **português sem acentos** (evita problema de encoding no
  monitor serial)
- Tags de log curtas e minúsculas: `modbus`, `inverter`, `wifi`, `prov`, `app`
- `ESP_ERROR_CHECK` só em inicialização; em runtime, tratar o erro e seguir
- Nada de `esp_restart()` como tratamento de erro genérico — perde uptime e
  derruba a rede à toa. Preferir recuperação em runtime (ex.: re-scan do endereço
  Modbus após 20 falhas consecutivas)
- Struct compartilhada sempre protegida por mutex; `inverter_poll()` trabalha
  numa cópia local e só commita se **todos** os blocos forem lidos com sucesso —
  nunca publicar snapshot meio antigo, meio novo