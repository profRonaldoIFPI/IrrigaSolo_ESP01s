/**
 * clienteMqtt.cpp — Implementação do Cliente MQTT Assíncrono (ADR-010, ADR-012, ADR-016, ADR-017)
 *
 * Responsável por telemetria periódica, tópicos dedicados de reboot, agendamentos
 * e espelhamento de logs (<mqttPubTopic>/log), além do tratamento seguro de comandos
 * remotos com proteção contra mensagens REBOOT retidas e desligamento pré-reinício.
 */

#include "clienteMqtt.h"
#include "agendador.h"
#include "autovigilancia.h"
#include "persistencia.h"
#include "relogioNtp.h"
#include "registradorLog.h"
#include <ESP8266WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>

// ---------------------------------------------------------------------------
// Instâncias e estado interno do módulo
// ---------------------------------------------------------------------------
static WiFiClient clienteTcpWifi;
static PubSubClient mqttClient(clienteTcpWifi);

static ConfiguracaoRede configRedeLocal;
static ConfiguracaoIrrigacao* ponteiroConfigIrrigacao = nullptr;

static unsigned long ultimaTentativaReconexaoMs      = 0;
static unsigned long instanteUltimaConexaoBrokerMs   = 0;
static const unsigned long INTERVALO_RECONEXAO_MQTT_MS = 10000UL;

/**
 * Callback invocado pelo módulo registradorLog para espelhar eventos no tópico
 * <mqttPublishTopic>/log quando o cliente estiver conectado (RF5.3, RF8.3, ADR-016).
 */
static void publicarLinhaLogNoBroker(const char* linhaFormatada) {
    if (!mqttClient.connected() || linhaFormatada == nullptr) {
        return;
    }

    char topicoLog[128];
    snprintf(topicoLog, sizeof(topicoLog), "%s/log", configRedeLocal.mqttPublishTopic);
    mqttClient.publish(topicoLog, linhaFormatada);
}

void registrarConfiguracaoIrrigacaoMqtt(ConfiguracaoIrrigacao* config) {
    ponteiroConfigIrrigacao = config;
}

void publicarStatusReboot() {
    if (!mqttClient.connected()) {
        return;
    }

    char topicoReboot[128];
    snprintf(topicoReboot, sizeof(topicoReboot), "%s/reboot", configRedeLocal.mqttPublishTopic);

    char payloadJson[256];
    snprintf(payloadJson,
             sizeof(payloadJson),
             "{\"id\":\"%s\",\"versao\":\"%s\",\"motivo_reset\":\"%s\",\"uptime\":%u,\"disparos_espurios\":%u}",
             configRedeLocal.mqttClientId,
             VERSAO_FIRMWARE,
             obterMotivoReset(),
             (uint32_t)(millis() / 1000UL),
             obterContadorDisparosEspurios());

    mqttClient.publish(topicoReboot, payloadJson);
}

void publicarAgendamentos() {
    if (!mqttClient.connected() || ponteiroConfigIrrigacao == nullptr) {
        return;
    }

    char topicoAgendamentos[128];
    snprintf(topicoAgendamentos, sizeof(topicoAgendamentos), "%s/agendamentos", configRedeLocal.mqttPublishTopic);

    char payloadJson[512];
    int posicao = snprintf(payloadJson,
                           sizeof(payloadJson),
                           "{\"id\":\"%s\",\"sessoes\":[",
                           configRedeLocal.mqttClientId);

    for (uint8_t i = 0; i < MAX_SESSOES_POR_CANAL; i++) {
        const SessaoIrrigacao& sessao = ponteiroConfigIrrigacao->canal1[i];
        posicao += snprintf(payloadJson + posicao,
                            sizeof(payloadJson) - posicao,
                            "{\"habilitada\":%s,\"inicio\":\"%s\",\"duracao\":%d}%s",
                            sessao.habilitada ? "true" : "false",
                            sessao.inicio,
                            sessao.duracao,
                            (i < MAX_SESSOES_POR_CANAL - 1) ? "," : "");
    }
    snprintf(payloadJson + posicao, sizeof(payloadJson) - posicao, "]}");

    mqttClient.publish(topicoAgendamentos, payloadJson);
}

/**
 * Callback assíncrona invocada pelo PubSubClient ao receber mensagens nos tópicos assinados.
 */
static void callbackMqtt(char* topic, byte* payload, unsigned int length) {
    char payloadStr[256];
    unsigned int tamanhoCopiar = length < (sizeof(payloadStr) - 1) ? length : (sizeof(payloadStr) - 1);
    memcpy(payloadStr, payload, tamanhoCopiar);
    payloadStr[tamanhoCopiar] = '\0';

    // 1. Processar payload JSON de atualização de agendamento (RF5.2)
    if (payloadStr[0] == '{') {
        JsonDocument documento;
        DeserializationError erro = deserializeJson(documento, payloadStr);
        if (!erro) {
            if (documento["inicio"].is<const char*>() && documento["duracao"].is<int>()) {
                int indiceBruto   = documento["sessao"] | 0;
                int duracaoBruta  = documento["duracao"].as<int>();

                if (indiceBruto >= 0 &&
                    indiceBruto < MAX_SESSOES_POR_CANAL &&
                    duracaoBruta >= 0 &&
                    duracaoBruta <= DURACAO_MAX_SESSAO_MIN &&
                    ponteiroConfigIrrigacao != nullptr) {
                    SessaoIrrigacao& sessao = ponteiroConfigIrrigacao->canal1[indiceBruto];
                    sessao.habilitada = documento["habilitada"] | true;
                    strlcpy(sessao.inicio, documento["inicio"].as<const char*>(), sizeof(sessao.inicio));
                    sessao.duracao = (uint8_t)duracaoBruta;

                    if (salvarConfiguracaoIrrigacao(*ponteiroConfigIrrigacao)) {
                        // CA-05 / ADR-017: Habilita o motor imediatamente sem exigir reboot
                        definirIrrigacaoConfigurada(true);
                        registrarEventoLog(NIVEL_LOG_INFO, "MQTT", "Agendamento atualizado via JSON e salvo no LittleFS.");
                        publicarAgendamentos();
                    } else {
                        registrarEventoLog(NIVEL_LOG_ERRO, "MQTT", "Falha ao persistir agendamento recebido via MQTT.");
                    }
                    return;
                } else {
                    registrarEventoLog(NIVEL_LOG_AVISO, "MQTT", "JSON de agendamento rejeitado: sessao ou duracao fora dos limites.");
                    return;
                }
            }
        } else {
            registrarEventoLog(NIVEL_LOG_AVISO, "MQTT", "Payload JSON invalido recebido no topico de comando.");
            return;
        }
    }

    // 2. Comandos textuais de controle e operação (RF5.2)
    if (strcmp(payloadStr, "LIGAR") == 0) {
        controleManual(1, true, "MANUAL_MQTT");
    } else if (strcmp(payloadStr, "DESLIGAR") == 0) {
        controleManual(1, false, "MANUAL_MQTT");
    } else if (strcmp(payloadStr, "AGENDAMENTOS") == 0 || strcmp(payloadStr, "OBTER_AGENDAMENTOS") == 0) {
        publicarAgendamentos();
    } else if (strcmp(payloadStr, "REBOOT") == 0 || strcmp(payloadStr, "RESET") == 0) {
        // RF5.3 / ADR-017: Ignora REBOOT recebido imediatamente na assinatura inicial (mensagem retained)
        if (millis() - instanteUltimaConexaoBrokerMs < JANELA_IGNORAR_REBOOT_RETIDO_MS) {
            registrarEventoLog(NIVEL_LOG_AVISO,
                               "MQTT",
                               "Comando REBOOT ignorado logo apos conexao (provavel mensagem retained).");
            return;
        }

        // RF6.4 / ADR-017: Garante relé fisicamente desligado antes de reiniciar
        desligarReleSeguranca("REBOOT_MQTT");
        registrarEventoLog(NIVEL_LOG_AVISO, "MQTT", "Comando REBOOT aceito via MQTT. Reiniciando dispositivo.");
        delay(300);
        ESP.restart();
    }
}

void inicializarMqtt(const ConfiguracaoRede& config, ConfiguracaoIrrigacao* configIrrigacao) {
    configRedeLocal = config;
    if (configIrrigacao != nullptr) {
        ponteiroConfigIrrigacao = configIrrigacao;
    }

    mqttClient.setServer(configRedeLocal.mqttBroker, configRedeLocal.mqttPort);
    mqttClient.setBufferSize(512);
    mqttClient.setCallback(callbackMqtt);

    definirCallbackPublicacaoLogMqtt(publicarLinhaLogNoBroker);
    ultimaTentativaReconexaoMs = 0;
}

static bool tentarConectarMqtt() {
    if (WiFi.status() != WL_CONNECTED) {
        return false;
    }

    const char* clientId = configRedeLocal.mqttClientId;
    bool conectado = false;

    if (strlen(configRedeLocal.mqttUser) > 0) {
        conectado = mqttClient.connect(clientId, configRedeLocal.mqttUser, configRedeLocal.mqttPassword);
    } else {
        conectado = mqttClient.connect(clientId);
    }

    if (conectado) {
        instanteUltimaConexaoBrokerMs = millis();

        mqttClient.subscribe(configRedeLocal.mqttSubscribeTopic);

        char topicoInscricaoAgendar[128];
        snprintf(topicoInscricaoAgendar, sizeof(topicoInscricaoAgendar), "%s/agendar", configRedeLocal.mqttSubscribeTopic);
        mqttClient.subscribe(topicoInscricaoAgendar);

        char topicoInscricaoReboot[128];
        snprintf(topicoInscricaoReboot, sizeof(topicoInscricaoReboot), "%s/reboot", configRedeLocal.mqttSubscribeTopic);
        mqttClient.subscribe(topicoInscricaoReboot);

        publicarStatusReboot();
        publicarAgendamentos();
        registrarEventoLog(NIVEL_LOG_INFO, "MQTT", "Conectado ao broker MQTT.", true);
        return true;
    }

    return false;
}

void processarMqtt() {
    if (!mqttClient.connected()) {
        unsigned long agoraMs = millis();
        if (agoraMs - ultimaTentativaReconexaoMs >= INTERVALO_RECONEXAO_MQTT_MS) {
            ultimaTentativaReconexaoMs = agoraMs;
            tentarConectarMqtt();
        }
    } else {
        mqttClient.loop();
    }
}

void publicarTelemetria(bool valvulaLigada, const char* ultimaIrrigacao, const char* proximaIrrigacao) {
    if (!mqttClient.connected()) {
        return;
    }

    IPAddress ip = WiFi.localIP();
    int32_t rssi = WiFi.RSSI();
    uint32_t heapLivre = ESP.getFreeHeap();
    uint32_t tempoOnline = (uint32_t)(millis() / 1000UL);
    uint32_t chipId = ESP.getChipId();
    uint32_t disparosEspurios = obterContadorDisparosEspurios();

    char payloadJson[512];
    snprintf(payloadJson,
             sizeof(payloadJson),
             "{\"id\":\"%s\",\"versao\":\"%s\",\"chip_id\":%u,\"ip\":\"%d.%d.%d.%d\",\"valvula\":\"%s\",\"bloqueio_termico\":%s,\"ntp_sync\":%s,\"ultima_irrigacao\":\"%s\",\"proxima_irrigacao\":\"%s\",\"uptime\":%u,\"rssi\":%d,\"heap_livre\":%u,\"motivo_reset\":\"%s\",\"disparos_espurios\":%u}",
             configRedeLocal.mqttClientId,
             VERSAO_FIRMWARE,
             chipId,
             ip[0], ip[1], ip[2], ip[3],
             valvulaLigada ? "LIGADA" : "DESLIGADA",
             obterEstadoBloqueioTermico() ? "true" : "false",
             relogioNtpSincronizado() ? "true" : "false",
             ultimaIrrigacao,
             proximaIrrigacao,
             tempoOnline,
             rssi,
             heapLivre,
             obterMotivoReset(),
             disparosEspurios);

    mqttClient.publish(configRedeLocal.mqttPublishTopic, payloadJson);
}

bool obterEstadoConexaoMqtt() {
    return mqttClient.connected();
}
