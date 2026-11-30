/**
 * servidorWeb.cpp — Implementação do Servidor Web Embarcado (ADR-002, ADR-009, ADR-016, ADR-017)
 *
 * Serve páginas HTML estáticas diretamente da memória Flash (PROGMEM) e expõe
 * APIs RESTful minimalistas:
 *   GET  /               → Dashboard principal (index_html)
 *   GET  /horarios       → Agendamentos (horarios_html)
 *   GET  /config         → Configuração de rede, MQTT e OTA (config_html)
 *   GET  /logs           → Visualizador do histórico de logs (logs_html — RF4.4)
 *   GET  /api/status     → JSON: hora, Wi-Fi, IP, estado relé e bloqueio térmico
 *   GET  /api/schedules  → JSON: retorna /irrigation.json completo
 *   POST /api/schedules  → Valida, persiste e ativa agendamentos imediatamente (CA-05)
 *   POST /api/control    → Controle manual com validação de bloqueio térmico
 *   GET  /api/network    → JSON: config de rede/MQTT sem expor senhas
 *   POST /api/network    → Desliga relé em segurança, salva config e reinicia Wi-Fi
 *   GET  /api/logs       → Streaming de /eventos.old + /eventos.log sem consumo de Heap
 *   POST /api/logs/clear → Limpa arquivos de histórico de logs no LittleFS
 */

#include "servidorWeb.h"
#include "persistencia.h"
#include "agendador.h"
#include "redeWifi.h"
#include "relogioNtp.h"
#include "clienteMqtt.h"
#include "registradorLog.h"
#include <ESP8266WebServer.h>
#include <ESP8266HTTPUpdateServer.h>
#include <ArduinoJson.h>

// Headers gerados automaticamente pelo html2c.py em tempo de compilação (ADR-002)
#include "index.h"
#include "horarios.h"
#include "config.h"
#include "logs.h"

// ---------------------------------------------------------------------------
// Instância do servidor e ponteiros para configurações
// ---------------------------------------------------------------------------
static ESP8266WebServer servidor(80);
static ESP8266HTTPUpdateServer atualizadorOta;
static ConfiguracaoRede*      ptrConfigRede      = nullptr;
static ConfiguracaoIrrigacao* ptrConfigIrrigacao = nullptr;

// ---------------------------------------------------------------------------
// Handlers de páginas HTML (servidas de PROGMEM)
// ---------------------------------------------------------------------------

static void handlePaginaIndex() {
    servidor.send_P(200, "text/html", index_html);
}

static void handlePaginaHorarios() {
    servidor.send_P(200, "text/html", horarios_html);
}

static void handlePaginaConfig() {
    servidor.send_P(200, "text/html", config_html);
}

static void handlePaginaLogs() {
    servidor.send_P(200, "text/html", logs_html);
}

// ---------------------------------------------------------------------------
// Handlers de API — Status, Controle e Logs
// ---------------------------------------------------------------------------

static void handleApiStatus() {
    JsonDocument documento;

    documento["time"]            = obterHoraFormatada();
    documento["date"]            = obterDataFormatada();
    documento["ntpSynced"]       = relogioNtpSincronizado();
    documento["wifiConnected"]   = estaConectadoSta();
    documento["ip"]              = obterIpAtual();
    documento["mqttConnected"]   = obterEstadoConexaoMqtt();
    documento["c1State"]         = obterEstadoRele(1);
    documento["thermalLock"]     = obterEstadoBloqueioTermico();
    documento["firmwareVersion"] = VERSAO_FIRMWARE;

    char buffer[384];
    serializeJson(documento, buffer, sizeof(buffer));
    servidor.send(200, "application/json", buffer);
}

static void handleApiControl() {
    if (!servidor.hasArg("channel") || !servidor.hasArg("state")) {
        servidor.send_P(400, "application/json", PSTR("{\"error\":\"Parâmetros 'channel' e 'state' obrigatórios.\"}"));
        return;
    }

    uint8_t canal  = servidor.arg("channel").toInt();
    bool    estado = servidor.arg("state").toInt() == 1;

    if (canal != 1) {
        servidor.send_P(400, "application/json", PSTR("{\"error\":\"Canal inválido. Apenas canal 1 disponível.\"}"));
        return;
    }

    if (estado && obterEstadoBloqueioTermico()) {
        servidor.send_P(409,
                        "application/json",
                        PSTR("{\"error\":\"Bobina em resfriamento térmico obrigatório (aguarde 10 min).\"}"));
        return;
    }

    controleManual(canal, estado, "MANUAL_WEB");
    servidor.send_P(200, "application/json", PSTR("{\"ok\":true}"));
}

static void handleApiGetLogs() {
    transmitirLogsHttp(servidor);
}

static void handleApiClearLogs() {
    if (limparHistoricoLogs()) {
        servidor.send_P(200, "application/json", PSTR("{\"ok\":true}"));
    } else {
        servidor.send_P(500, "application/json", PSTR("{\"error\":\"LittleFS indisponível.\"}"));
    }
}

// ---------------------------------------------------------------------------
// Handlers de API — Agendamentos
// ---------------------------------------------------------------------------

static void handleApiGetSchedules() {
    if (ptrConfigIrrigacao == nullptr) {
        servidor.send_P(500, "application/json", PSTR("{\"error\":\"Configuração não inicializada.\"}"));
        return;
    }

    JsonDocument documento;
    JsonArray arrayCh1 = documento["channel1"].to<JsonArray>();
    for (uint8_t i = 0; i < MAX_SESSOES_POR_CANAL; i++) {
        JsonObject sessao = arrayCh1.add<JsonObject>();
        sessao["enabled"]  = ptrConfigIrrigacao->canal1[i].habilitada;
        sessao["start"]    = ptrConfigIrrigacao->canal1[i].inicio;
        sessao["duration"] = ptrConfigIrrigacao->canal1[i].duracao;
    }

    char buffer[384];
    serializeJson(documento, buffer, sizeof(buffer));
    servidor.send(200, "application/json", buffer);
}

static void handleApiPostSchedules() {
    if (ptrConfigIrrigacao == nullptr) {
        servidor.send_P(500, "application/json", PSTR("{\"error\":\"Configuração não inicializada.\"}"));
        return;
    }

    JsonDocument documento;
    DeserializationError erro = deserializeJson(documento, servidor.arg("plain"));

    if (erro) {
        registrarEventoLog(NIVEL_LOG_AVISO, "WEB", "Falha ao parsear JSON em POST /api/schedules.");
        servidor.send_P(400, "application/json", PSTR("{\"error\":\"JSON inválido.\"}"));
        return;
    }

    ConfiguracaoIrrigacao configTemporaria;
    JsonArray arrayCh1 = documento["channel1"].as<JsonArray>();

    for (uint8_t i = 0; i < MAX_SESSOES_POR_CANAL; i++) {
        if (arrayCh1 && i < arrayCh1.size()) {
            JsonObject sessao = arrayCh1[i];
            int duracaoBruta  = sessao["duration"] | 0;
            if (duracaoBruta < 0 || duracaoBruta > DURACAO_MAX_SESSAO_MIN) {
                servidor.send_P(400,
                                "application/json",
                                PSTR("{\"error\":\"Duração inválida (permitido: 0 a 120 min).\"}"));
                return;
            }

            configTemporaria.canal1[i].habilitada = sessao["enabled"] | false;
            strlcpy(configTemporaria.canal1[i].inicio,
                    sessao["start"] | "00:00",
                    sizeof(configTemporaria.canal1[i].inicio));
            configTemporaria.canal1[i].duracao = (uint8_t)duracaoBruta;
        } else {
            configTemporaria.canal1[i].habilitada = false;
            strlcpy(configTemporaria.canal1[i].inicio, "00:00", sizeof(configTemporaria.canal1[i].inicio));
            configTemporaria.canal1[i].duracao = 0;
        }
    }

    *ptrConfigIrrigacao = configTemporaria;

    if (salvarConfiguracaoIrrigacao(*ptrConfigIrrigacao)) {
        // CA-05 / ADR-017: Ativa imediatamente o motor de agendamento sem exigir reboot
        definirIrrigacaoConfigurada(true);
        registrarEventoLog(NIVEL_LOG_INFO, "WEB", "Programacao de horarios salva via interface web.");
        servidor.send_P(200, "application/json", PSTR("{\"ok\":true}"));
    } else {
        registrarEventoLog(NIVEL_LOG_ERRO, "WEB", "Falha ao gravar /irrigation.json no LittleFS.");
        servidor.send_P(500, "application/json", PSTR("{\"error\":\"Falha ao salvar no LittleFS.\"}"));
    }
}

// ---------------------------------------------------------------------------
// Handlers de API — Configuração de Rede
// ---------------------------------------------------------------------------

static void handleApiGetNetwork() {
    if (ptrConfigRede == nullptr) {
        servidor.send_P(500, "application/json", PSTR("{\"error\":\"Configuração não inicializada.\"}"));
        return;
    }

    JsonDocument documento;
    documento["ssidAp"]          = ptrConfigRede->ssidAp;
    documento["ssidSta"]         = ptrConfigRede->ssidSta;
    documento["ntpServer"]       = ptrConfigRede->servidorNtp;
    documento["timeZone"]        = ptrConfigRede->fusoHorario;
    documento["ntpSyncInterval"] = ptrConfigRede->intervaloSyncNtp;

    documento["mqttBroker"]      = ptrConfigRede->mqttBroker;
    documento["mqttPort"]        = ptrConfigRede->mqttPort;
    documento["mqttUser"]        = ptrConfigRede->mqttUser;
    documento["mqttClientId"]    = ptrConfigRede->mqttClientId;
    documento["mqttPubTopic"]    = ptrConfigRede->mqttPublishTopic;
    documento["mqttSubTopic"]    = ptrConfigRede->mqttSubscribeTopic;
    documento["mqttInterval"]    = ptrConfigRede->mqttInterval;
    documento["firmwareVersion"] = VERSAO_FIRMWARE;

    char buffer[384];
    serializeJson(documento, buffer, sizeof(buffer));
    servidor.send(200, "application/json", buffer);
}

static void handleApiPostNetwork() {
    if (ptrConfigRede == nullptr) {
        servidor.send_P(500, "application/json", PSTR("{\"error\":\"Configuração não inicializada.\"}"));
        return;
    }

    JsonDocument documento;
    DeserializationError erro = deserializeJson(documento, servidor.arg("plain"));

    if (erro) {
        registrarEventoLog(NIVEL_LOG_AVISO, "WEB", "Falha ao parsear JSON em POST /api/network.");
        servidor.send_P(400, "application/json", PSTR("{\"error\":\"JSON inválido.\"}"));
        return;
    }

    if (documento["ssidAp"].is<const char*>()) {
        strlcpy(ptrConfigRede->ssidAp, documento["ssidAp"], sizeof(ptrConfigRede->ssidAp));
    }
    if (documento["pwdAp"].is<const char*>()) {
        strlcpy(ptrConfigRede->senhaAp, documento["pwdAp"], sizeof(ptrConfigRede->senhaAp));
    }
    if (documento["ssidSta"].is<const char*>()) {
        strlcpy(ptrConfigRede->ssidSta, documento["ssidSta"], sizeof(ptrConfigRede->ssidSta));
    }
    if (documento["pwdSta"].is<const char*>()) {
        strlcpy(ptrConfigRede->senhaSta, documento["pwdSta"], sizeof(ptrConfigRede->senhaSta));
    }
    if (documento["ntpServer"].is<const char*>()) {
        strlcpy(ptrConfigRede->servidorNtp, documento["ntpServer"], sizeof(ptrConfigRede->servidorNtp));
    }
    if (documento["timeZone"].is<int>()) {
        ptrConfigRede->fusoHorario = documento["timeZone"];
    }
    if (documento["ntpSyncInterval"].is<unsigned long>()) {
        unsigned long intervaloNtp = documento["ntpSyncInterval"];
        ptrConfigRede->intervaloSyncNtp = intervaloNtp >= 60 ? intervaloNtp : 60;
    }

    if (documento["mqttBroker"].is<const char*>()) {
        strlcpy(ptrConfigRede->mqttBroker, documento["mqttBroker"], sizeof(ptrConfigRede->mqttBroker));
    }
    if (documento["mqttPort"].is<int>()) {
        ptrConfigRede->mqttPort = documento["mqttPort"];
    }
    if (documento["mqttUser"].is<const char*>()) {
        strlcpy(ptrConfigRede->mqttUser, documento["mqttUser"], sizeof(ptrConfigRede->mqttUser));
    }
    if (documento["mqttPwd"].is<const char*>()) {
        strlcpy(ptrConfigRede->mqttPassword, documento["mqttPwd"], sizeof(ptrConfigRede->mqttPassword));
    }
    if (documento["mqttClientId"].is<const char*>()) {
        strlcpy(ptrConfigRede->mqttClientId, documento["mqttClientId"], sizeof(ptrConfigRede->mqttClientId));
    }
    if (documento["mqttPubTopic"].is<const char*>()) {
        strlcpy(ptrConfigRede->mqttPublishTopic, documento["mqttPubTopic"], sizeof(ptrConfigRede->mqttPublishTopic));
    }
    if (documento["mqttSubTopic"].is<const char*>()) {
        strlcpy(ptrConfigRede->mqttSubscribeTopic, documento["mqttSubTopic"], sizeof(ptrConfigRede->mqttSubscribeTopic));
    }
    if (documento["mqttInterval"].is<int>()) {
        int intervaloMqtt = documento["mqttInterval"];
        ptrConfigRede->mqttInterval = intervaloMqtt >= 1 ? (uint16_t)intervaloMqtt : 1;
    }

    if (!salvarConfiguracaoRede(*ptrConfigRede)) {
        registrarEventoLog(NIVEL_LOG_ERRO, "WEB", "Falha ao salvar /network.json no LittleFS.");
        servidor.send_P(500, "application/json", PSTR("{\"error\":\"Falha ao salvar no LittleFS.\"}"));
        return;
    }

    servidor.send_P(200,
                    "application/json",
                    PSTR("{\"ok\":true,\"message\":\"Configuração salva. Reconectando...\"}"));

    // RF6.4 / ADR-017: Fecha a solenoide antes da rotina de reconexão Wi-Fi (até 15s)
    desligarReleSeguranca("RECONFIG_REDE");
    registrarEventoLog(NIVEL_LOG_INFO, "WEB", "Configuracao de rede salva. Reinicializando interfaces.");

    delay(500);
    inicializarWifi(*ptrConfigRede);
    inicializarNtp(*ptrConfigRede);
    inicializarMqtt(*ptrConfigRede, ptrConfigIrrigacao);
}

static void handleNaoEncontrado() {
    servidor.send_P(404, "text/plain", PSTR("404 - Página não encontrada."));
}

// ---------------------------------------------------------------------------
// Implementações públicas
// ---------------------------------------------------------------------------

void inicializarServidor(ConfiguracaoRede* configRede, ConfiguracaoIrrigacao* configIrrigacao) {
    ptrConfigRede      = configRede;
    ptrConfigIrrigacao = configIrrigacao;

    // Páginas HTML (servidas de PROGMEM)
    servidor.on("/",         HTTP_GET, handlePaginaIndex);
    servidor.on("/horarios", HTTP_GET, handlePaginaHorarios);
    servidor.on("/config",   HTTP_GET, handlePaginaConfig);
    servidor.on("/logs",     HTTP_GET, handlePaginaLogs);

    // APIs de status, controle e logs
    servidor.on("/api/status",     HTTP_GET,  handleApiStatus);
    servidor.on("/api/control",    HTTP_POST, handleApiControl);
    servidor.on("/api/logs",       HTTP_GET,  handleApiGetLogs);
    servidor.on("/api/logs/clear", HTTP_POST, handleApiClearLogs);

    // APIs de agendamentos
    servidor.on("/api/schedules", HTTP_GET,  handleApiGetSchedules);
    servidor.on("/api/schedules", HTTP_POST, handleApiPostSchedules);

    // APIs de rede e OTA
    servidor.on("/api/network", HTTP_GET,  handleApiGetNetwork);
    servidor.on("/api/network", HTTP_POST, handleApiPostNetwork);

    atualizadorOta.setup(&servidor);
    servidor.onNotFound(handleNaoEncontrado);

    servidor.begin();
}

void processarRequisicoes() {
    servidor.handleClient();
}
