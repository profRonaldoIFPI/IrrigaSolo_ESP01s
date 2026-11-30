# Diretório `/src` — Código-Fonte Principal

## Objetivo

Este diretório contém os arquivos de implementação (`.cpp`) do firmware IrrigaSolo adaptado para o microcontrolador **ESP8266 ESP-01S**. Cada arquivo corresponde a um módulo funcional do sistema, seguindo o princípio de separação de responsabilidades.

## Conteúdo

| Arquivo | Responsabilidade |
|---|---|
| `main.cpp` | Ponto de entrada do firmware. Orquestra `setup()` e o Super Loop não-bloqueante (`loop()`). |
| [persistencia.cpp](persistencia.cpp) | Leitura/escrita de configurações JSON no LittleFS (`/network.json` e `/irrigation.json`, ADR-004). |
| [redeWifi.cpp](redeWifi.cpp) | Gerenciamento de Wi-Fi AP/STA com fallback e reconexão periódica assíncrona (RF2, ADR-013). |
| [relogioNtp.cpp](relogioNtp.cpp) | Sincronização NTP e formatação de data/hora (RF1.2). |
| [agendador.cpp](agendador.cpp) | Motor de agendamento, proteção térmica fracionada da solenoide, controle manual com desacoplamento assíncrono (ADR-015) e proteção anti-ruído no GPIO 0 (ADR-005, ADR-011, ADR-012). |
| [servidorWeb.cpp](servidorWeb.cpp) | Servidor HTTP com endpoints RESTful, OTA `/update` e páginas servidas via PROGMEM (ADR-002, ADR-009). |
| [clienteMqtt.cpp](clienteMqtt.cpp) | Publicação de telemetria, tópicos dedicados de reboot, agendamentos e logs, e recepção assíncrona de comandos (ADR-010, ADR-012, ADR-016). |
| [autovigilancia.cpp](autovigilancia.cpp) | Watchdog de heap, auto-recuperação do rádio Wi-Fi, motivo detalhado de reset e reset preventivo de 24h. |
| [registradorLog.cpp](registradorLog.cpp) | Persistência rotativa de logs em `/eventos.log` e `/eventos.old` (4 KB cada), rate-limit de Flash e streaming HTTP sem alocação de Heap (ADR-016). |

## Dependências / Relações

Os arquivos `.cpp` deste diretório dependem dos headers (`.h`) definidos em `/include`. O `main.cpp` é o orquestrador que inicializa e coordena todos os módulos na sequência estrita definida pelo ADR-007.

```mermaid
flowchart LR
    subgraph "/include (headers)"
        H1["pinosHardware.h"]
        H2["estruturas.h"]
        H3["*.h (módulos)"]
    end
    subgraph "/src (implementação)"
        M["main.cpp"]
        S["módulos.cpp"]
    end
    H1 --> M
    H2 --> M
    H3 --> S
    S --> M
```

### Fluxo de Proteção Anti-Ruído e Disjuntor Térmico Físico no GPIO 0 (ADR-012 e ADR-017)

O diagrama abaixo ilustra como o Super Loop supervisiona fisicamente o pino `GPIO 0` em duas camadas independentes: debelando pulsos espúrios de interferência eletromagnética e cortando a alimentação caso a bobina permaneça energizada continuamente por 11 minutos.

```mermaid
flowchart TD
    A["Super Loop (main.cpp)"] --> B["verificarEProtegerEstadoReleFisico()"]
    B --> C{"GPIO 0 está HIGH?"}
    C -- "Não" --> D["Continua execução normal"]
    C -- "Sim" --> E{"Autorizado e fora de<br>Bloqueio Térmico?"}
    E -- "Não (Ruído/Bloqueio)" --> F["digitalWrite(0, LOW) Imediato"]
    F --> G["contadorDisparosEspurios++ e Log persistente"]
    E -- "Sim" --> H{"Tempo contínuo HIGH<br>>= 11 minutos?"}
    H -- "Não" --> D
    H -- "Sim (Risco de Queima)" --> I["digitalWrite(0, LOW) + Bloqueio Térmico de 10 min"]
    I --> J["Grava ERRO em /eventos.log e publica em MQTT"]
```

### Fluxo de Desacoplamento Assíncrono do Relé (ADR-015)

```mermaid
flowchart TD
    CMD["Comando de Rede (MQTT / HTTP)"] --> REG["controleManual(): Registra intenção e ativa acionamentoPendente"]
    REG --> RET["Retorna imediatamente (libera callback e socket TCP)"]
    RET --> LOOP["Super Loop (loop em main.cpp)"]
    LOOP --> PROC["processarAcionamentoRele()"]
    PROC --> TEST{"Passaram 150 ms?<br>(ATRASO_DESACOPLAMENTO_RELE_MS)"}
    TEST -- "Não" --> LOOP
    TEST -- "Sim" --> WRITE["setarEstadoReleFisico(): Chaveia pino GPIO 0 de forma segura"]
```

