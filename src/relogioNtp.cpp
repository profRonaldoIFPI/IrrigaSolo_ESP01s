/**
 * relogioNtp.cpp — Implementação do Módulo de Sincronização NTP Resiliente
 *
 * Corrige o comportamento bloqueante padrão da biblioteca NTPClient quando
 * sem acesso à internet (ADR-017, RF1.2, RF1.3):
 *   - Nunca tenta consultas UDP/DNS quando desconectado da rede Wi-Fi STA.
 *   - Aplica backoff de 60s após falhas para impedir congelamento do Super Loop.
 *   - Rastreia se o relógio já sincronizou ao menos uma vez desde o boot.
 */

#include "relogioNtp.h"
#include "registradorLog.h"
#include <ESP8266WiFi.h>
#include <WiFiUdp.h>
#include <NTPClient.h>
#include <time.h>

// ---------------------------------------------------------------------------
// Instâncias e estado interno do módulo
// ---------------------------------------------------------------------------
static WiFiUDP udpNtp;
static NTPClient clienteNtp(udpNtp);

static bool sincronizacaoValidaObtida          = false;
static bool houveFalhaRecente                  = false;
static unsigned long ultimaTentativaFalhaMs    = 0;
static unsigned long ultimaSincronizacaoOkMs   = 0;
static uint32_t intervaloSyncConfiguradoMs     = INTERVALO_NTP_PADRAO * 1000UL;

static const char* const NOMES_MESES[] = {
    "Janeiro", "Fevereiro", "Março",    "Abril",
    "Maio",    "Junho",     "Julho",    "Agosto",
    "Setembro","Outubro",   "Novembro", "Dezembro"
};

// ---------------------------------------------------------------------------
// Função auxiliar interna de tentativa controlada
// ---------------------------------------------------------------------------
static bool executarTentativaSyncNtp() {
    if (WiFi.status() != WL_CONNECTED) {
        houveFalhaRecente      = true;
        ultimaTentativaFalhaMs = millis();
        return false;
    }

    if (clienteNtp.forceUpdate() && clienteNtp.isTimeSet()) {
        bool primeiroSync = !sincronizacaoValidaObtida;
        sincronizacaoValidaObtida = true;
        houveFalhaRecente         = false;
        ultimaSincronizacaoOkMs   = millis();

        if (primeiroSync) {
            registrarEventoLog(NIVEL_LOG_INFO, "NTP", "Primeira sincronizacao NTP concluida com sucesso.");
        }
        return true;
    }

    houveFalhaRecente      = true;
    ultimaTentativaFalhaMs = millis();
    return false;
}

// ---------------------------------------------------------------------------
// Implementações públicas
// ---------------------------------------------------------------------------

void inicializarNtp(const ConfiguracaoRede& configRede) {
    long offsetSegundos = (long)configRede.fusoHorario * 3600L;
    uint32_t segundosIntervalo = configRede.intervaloSyncNtp >= 60
                                     ? configRede.intervaloSyncNtp
                                     : INTERVALO_NTP_PADRAO;
    intervaloSyncConfiguradoMs = segundosIntervalo * 1000UL;

    clienteNtp.setPoolServerName(configRede.servidorNtp);
    clienteNtp.setTimeOffset(offsetSegundos);
    clienteNtp.setUpdateInterval(intervaloSyncConfiguradoMs);
    clienteNtp.begin();

    if (!executarTentativaSyncNtp()) {
        registrarEventoLog(NIVEL_LOG_AVISO,
                           "NTP",
                           "Sincronizacao NTP inicial pendente (sem internet/AP). Backoff de 60s ativo.");
    }
}

void atualizarNtp() {
    if (WiFi.status() != WL_CONNECTED) {
        return;
    }

    unsigned long agoraMs = millis();
    bool precisaSincronizar = !sincronizacaoValidaObtida ||
                              (agoraMs - ultimaSincronizacaoOkMs >= intervaloSyncConfiguradoMs);

    if (!precisaSincronizar) {
        return;
    }

    // ADR-017: Se a última tentativa falhou, respeita janela não-bloqueante de 60s
    if (houveFalhaRecente && (agoraMs - ultimaTentativaFalhaMs < INTERVALO_RETRY_NTP_FALHA_MS)) {
        return;
    }

    executarTentativaSyncNtp();
}

bool relogioNtpSincronizado() {
    return sincronizacaoValidaObtida;
}

void obterCarimboDataHoraCompacto(char* buffer, size_t tamanhoMax) {
    if (buffer == nullptr || tamanhoMax == 0) {
        return;
    }

    if (!sincronizacaoValidaObtida) {
        strlcpy(buffer, "--/-- --:--:--", tamanhoMax);
        return;
    }

    time_t tempoBruto = (time_t)clienteNtp.getEpochTime();
    struct tm* infoTempo = gmtime(&tempoBruto);
    if (infoTempo == nullptr) {
        strlcpy(buffer, "--/-- --:--:--", tamanhoMax);
        return;
    }

    snprintf(buffer,
             tamanhoMax,
             "%02d/%02d %02d:%02d:%02d",
             infoTempo->tm_mday,
             infoTempo->tm_mon + 1,
             infoTempo->tm_hour,
             infoTempo->tm_min,
             infoTempo->tm_sec);
}

String obterHoraFormatada() {
    if (!sincronizacaoValidaObtida) {
        return String(F("--:--:--"));
    }
    return clienteNtp.getFormattedTime();
}

String obterDataFormatada() {
    if (!sincronizacaoValidaObtida) {
        return String(F("Aguardando sincronização NTP"));
    }

    time_t tempoBruto = (time_t)clienteNtp.getEpochTime();
    struct tm* infoTempo = gmtime(&tempoBruto);
    if (infoTempo == nullptr) {
        return String(F("-- de -- de ----"));
    }

    char bufferData[32];
    snprintf(bufferData,
             sizeof(bufferData),
             "%02d de %s de %d",
             infoTempo->tm_mday,
             NOMES_MESES[infoTempo->tm_mon],
             infoTempo->tm_year + 1900);

    return String(bufferData);
}

int obterMinutosDesdeMeiaNoite() {
    if (!sincronizacaoValidaObtida) {
        return -1;
    }
    return clienteNtp.getHours() * 60 + clienteNtp.getMinutes();
}
