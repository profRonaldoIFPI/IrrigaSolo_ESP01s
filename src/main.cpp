/**
 * main.cpp — Ponto de Entrada do Firmware IrrigaSolo (ESP-01S)
 *
 * Orquestra a inicialização segura e o Super Loop não-bloqueante do sistema
 * adaptado para o microcontrolador ESP8266 ESP-01S integrado ao módulo relé v4.0.
 *
 * Sequência de inicialização (ADR-007, ADR-014, ADR-016, ADR-017):
 *   1. inicializarReles()          → GPIO 0 em LOW imediato antes de tudo (CA-01)
 *   2. Serial.begin()              → Telemetria Serial a 115200 bps (ADR-008)
 *   3. inicializarLittleFS()       → Sistema de arquivos LittleFS (1MB Flash)
 *   4. inicializarRegistradorLog() → Histórico rotativo de eventos no LittleFS (ADR-016)
 *   5. carregarConfiguracoes()     → /network.json + /irrigation.json (ADR-004)
 *   6. inicializarWifi()           → Conexão STA com fallback AP (RF2, ADR-013)
 *   7. inicializarNtp()            → Sincronização de relógio via NTP (RF1.2)
 *   8. inicializarMqtt()           → Cliente MQTT não-bloqueante (RF5, ADR-010)
 *   9. inicializarServidor()       → Servidor HTTP na porta 80, /logs e OTA /update
 *  10. inicializarAutovigilancia() → Diagnóstico de boot, watchdog e reset de 24h
 */

#include "pinosHardware.h"
#include "estruturas.h"
#include "persistencia.h"
#include "redeWifi.h"
#include "relogioNtp.h"
#include "agendador.h"
#include "servidorWeb.h"
#include "clienteMqtt.h"
#include "autovigilancia.h"
#include "registradorLog.h"

// ---------------------------------------------------------------------------
// Variáveis globais do sistema
// ---------------------------------------------------------------------------

/** Configuração de rede carregada do LittleFS (ADR-004) */
static ConfiguracaoRede configRede;

/** Configuração de irrigação carregada do LittleFS (ADR-004) */
static ConfiguracaoIrrigacao configIrrigacao;

/** Timestamps das avaliações periódicas no Super Loop (controle via millis) */
static unsigned long ultimaAvaliacaoMs      = 0;
static unsigned long ultimaPublicacaoMqttMs = 0;

// ---------------------------------------------------------------------------
// setup() — Inicialização Segura do Sistema (ADR-007)
// ---------------------------------------------------------------------------

void setup() {
    // PASSO 1: Segurança elétrica imediata — Relé em LOW antes de tudo (ADR-007, CA-01)
    inicializarReles();

    // PASSO 2: Telemetria Serial (ADR-008)
    Serial.begin(VELOCIDADE_SERIAL);
    Serial.println();
    Serial.println(F("========================================"));
    Serial.println(F("  IrrigaSolo ESP-01S — Inicializando..."));
    Serial.println(F("========================================"));

    // PASSO 3 e 4: Sistema de Arquivos (LittleFS) e Módulo de Logs Persistentes (ADR-016)
    bool littleFsPronto = inicializarLittleFS();
    inicializarRegistradorLog(littleFsPronto);

    if (!littleFsPronto) {
        registrarEventoLog(NIVEL_LOG_ERRO, "BOOT", "Falha ao montar LittleFS. Operando com defaults em RAM.");
    }

    // PASSO 5: Carregar Configurações Persistentes (ADR-004)
    carregarConfiguracaoRede(configRede);
    bool irrigacaoValida = carregarConfiguracaoIrrigacao(configIrrigacao);
    definirIrrigacaoConfigurada(irrigacaoValida);

    if (!irrigacaoValida) {
        registrarEventoLog(NIVEL_LOG_AVISO,
                           "CONFIG",
                           "/irrigation.json ausente ou invalido. Agendamentos inibidos; protecao manual ativa.");
    }

    // PASSO 6: Wi-Fi (STA ou AP com fallback) — ADR-003, RF2
    inicializarWifi(configRede);

    // PASSO 7: NTP — Sincronização de Relógio (RF1.2)
    inicializarNtp(configRede);

    // PASSO 8: MQTT — Inicializar cliente e hook de log remoto (ADR-010, ADR-016)
    inicializarMqtt(configRede, &configIrrigacao);

    // PASSO 9: Servidor Web HTTP e rota OTA /update
    inicializarServidor(&configRede, &configIrrigacao);

    // PASSO 10: Autovigilância e registro da razão detalhada do último reset
    inicializarAutovigilancia();

    Serial.println(F("========================================"));
    Serial.println(F("  IrrigaSolo pronto para operar."));
    Serial.println(F("========================================"));
}

// ---------------------------------------------------------------------------
// loop() — Super Loop Não-Bloqueante (ADR-005, ADR-017)
// ---------------------------------------------------------------------------

void loop() {
    // 1. Supervisão física contínua do GPIO 0: anti-ruído + disjuntor térmico de 11 min (RF6.3, RF6.4)
    verificarEProtegerEstadoReleFisico();

    // 2. Execução do chaveamento físico com desacoplamento assíncrono de 150ms (ADR-015)
    processarAcionamentoRele();

    // 3. Atendimento das requisições HTTP e streaming de logs
    processarRequisicoes();

    // 4. Monitoramento Wi-Fi STA e auto-reconexão periódica (RF2.3, ADR-013)
    verificarConexaoWifi();

    // 5. Atualização não-bloqueante do relógio NTP (RF1.2, ADR-017)
    atualizarNtp();

    // 6. Processamento da fila e reconexão assíncrona do MQTT (RF5.2)
    processarMqtt();

    // 7. Rotinas do módulo de autovigilância (Heap, Wi-Fi prolongado e reset de 24h)
    processarAutovigilancia();

    unsigned long agora = millis();

    // 8. Avaliação a cada 1s — executa INCONDICIONALMENTE para garantir o timeout
    //    manual de 10 minutos mesmo quando /irrigation.json não existir (RF1.4, ADR-017).
    if (agora - ultimaAvaliacaoMs >= INTERVALO_AVALIACAO_MS) {
        ultimaAvaliacaoMs = agora;
        int minutoAtual = obterMinutosDesdeMeiaNoite();
        avaliarAgendamentos(configIrrigacao, minutoAtual, relogioNtpSincronizado());
    }

    // 9. Publicação periódica de telemetria MQTT (intervalo mínimo seguro de 1s — RF5.1)
    uint32_t intervaloMqttMs = (configRede.mqttInterval > 0 ? configRede.mqttInterval : 10) * 1000UL;
    if (agora - ultimaPublicacaoMqttMs >= intervaloMqttMs) {
        ultimaPublicacaoMqttMs = agora;

        char ultimaIrrigacao[6]  = "--:--";
        char proximaIrrigacao[6] = "--:--";
        int minutoAtual = obterMinutosDesdeMeiaNoite();
        obterUltimaIrrigacao(configIrrigacao, minutoAtual, ultimaIrrigacao, sizeof(ultimaIrrigacao));
        obterProximaIrrigacao(configIrrigacao, minutoAtual, proximaIrrigacao, sizeof(proximaIrrigacao));

        publicarTelemetria(obterEstadoRele(1), ultimaIrrigacao, proximaIrrigacao);
    }
}
