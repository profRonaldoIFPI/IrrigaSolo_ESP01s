/**
 * autovigilancia.cpp — Implementação do Módulo de Autovigilância e Diagnóstico de Boot
 *
 * Monitora integridade da memória RAM (Heap), conectividade prolongada Wi-Fi STA
 * (mesmo durante fallback WIFI_AP_STA) e executa reset preventivo de 24h,
 * assegurando sempre o desligamento físico prévio da válvula solenoide (ADR-017).
 */

#include "autovigilancia.h"
#include "agendador.h"
#include "redeWifi.h"
#include "registradorLog.h"
#include <ESP8266WiFi.h>

extern "C" {
#include <user_interface.h>
}

// ---------------------------------------------------------------------------
// Variáveis internas de controle (convenção camelCase em Português)
// ---------------------------------------------------------------------------
static unsigned long ultimoMonitoramentoMs    = 0;
static unsigned long ultimoWifiConectadoMs    = 0;
static bool wifiEstavaConectado               = true;

/** Buffer estático contendo o motivo resumido do último reset para telemetria */
static char motivoResetBuffer[48] = "Power-on / Desconhecido";

/** Contador de amostras consecutivas de Heap abaixo do limiar seguro */
static uint8_t leiturasHeapBaixo = 0;

// ---------------------------------------------------------------------------
// Constantes operacionais de saúde do sistema
// ---------------------------------------------------------------------------
static const unsigned long INTERVALO_MONITORAMENTO_MS = 10000UL;    // Verificação a cada 10s
static const unsigned long TEMPO_MAX_DESCONECTADO_MS  = 3600000UL;  // 1 hora sem STA
static const unsigned long INTERVALO_RESET_DIARIO_MS  = 86400000UL; // 24 horas
static const uint32_t LIMITE_HEAP_CRITICO             = 6000;       // 6 KB mínimos livres

/**
 * Executa desligamento seguro da válvula, registra o motivo em Flash e reinicia o chip.
 */
static void executarReinicioSeguro(NivelLog nivel, const char* motivoCurto, const char* descricaoLog) {
    desligarReleSeguranca(motivoCurto);
    registrarEventoLog(nivel, "WATCHDOG", descricaoLog);
    delay(300); // Permite esvaziar buffer UART/TCP após o relé já estar fisicamente em LOW
    ESP.restart();
}

// ---------------------------------------------------------------------------
// Implementações públicas
// ---------------------------------------------------------------------------

const char* obterMotivoReset() {
    return motivoResetBuffer;
}

void inicializarAutovigilancia() {
    unsigned long agoraMs = millis();
    ultimoMonitoramentoMs = agoraMs;
    ultimoWifiConectadoMs = agoraMs;
    wifiEstavaConectado   = estaConectadoSta();
    leiturasHeapBaixo     = 0;

    String razaoSdk = ESP.getResetReason();
    if (razaoSdk.length() > 0) {
        strlcpy(motivoResetBuffer, razaoSdk.c_str(), sizeof(motivoResetBuffer));
    }

    rst_info* infoReset = ESP.getResetInfoPtr();
    char mensagemBoot[160];
    if (infoReset != nullptr) {
        snprintf(mensagemBoot,
                 sizeof(mensagemBoot),
                 "Boot %s concluido. Reset: %s (code=%u exc=%u epc1=0x%08x)",
                 VERSAO_FIRMWARE,
                 motivoResetBuffer,
                 (unsigned int)infoReset->reason,
                 (unsigned int)infoReset->exccause,
                 (unsigned int)infoReset->epc1);
    } else {
        snprintf(mensagemBoot,
                 sizeof(mensagemBoot),
                 "Boot %s concluido. Reset: %s",
                 VERSAO_FIRMWARE,
                 motivoResetBuffer);
    }

    registrarEventoLog(NIVEL_LOG_INFO, "BOOT", mensagemBoot);
}

void processarAutovigilancia() {
    unsigned long agoraMs = millis();

    // 1. Reinício preventivo programado de 24 horas (apenas quando a válvula estiver fechada)
    if (agoraMs >= INTERVALO_RESET_DIARIO_MS) {
        if (!obterEstadoRele(1)) {
            executarReinicioSeguro(NIVEL_LOG_INFO,
                                   "RESET_24H",
                                   "Executando reinicio preventivo programado de 24 horas.");
        }
    }

    // 2. Verificações periódicas a cada 10 segundos (não-bloqueantes)
    if (agoraMs - ultimoMonitoramentoMs < INTERVALO_MONITORAMENTO_MS) {
        return;
    }
    ultimoMonitoramentoMs = agoraMs;

    // A) Monitoramento de exaustão de memória RAM (Heap)
    uint32_t heapLivre = ESP.getFreeHeap();
    if (heapLivre < LIMITE_HEAP_CRITICO) {
        leiturasHeapBaixo++;

        if (leiturasHeapBaixo >= 3 && !obterEstadoRele(1)) {
            executarReinicioSeguro(NIVEL_LOG_ERRO,
                                   "HEAP_CRITICO",
                                   "Heap critico persistente com valvula fechada. Reiniciando.");
        } else if (leiturasHeapBaixo >= 6) {
            // Se persistir por 60s mesmo com válvula aberta, fecha em segurança antes de travar por OOM
            executarReinicioSeguro(NIVEL_LOG_ERRO,
                                   "HEAP_EMERGENCIA",
                                   "Heap critico severo por 60s! Desligando valvula e reiniciando.");
        }
    } else {
        leiturasHeapBaixo = 0;
    }

    // B) Monitoramento de perda prolongada do Wi-Fi STA (funciona inclusive em fallback WIFI_AP_STA)
    if (possuiSsidStaConfigurado()) {
        if (estaConectadoSta()) {
            ultimoWifiConectadoMs = agoraMs;
            wifiEstavaConectado   = true;
        } else {
            if (wifiEstavaConectado) {
                ultimoWifiConectadoMs = agoraMs;
                wifiEstavaConectado   = false;
            }

            // Só reinicia após 1h offline se a válvula estiver desligada e ninguém estiver conectado no AP
            if ((agoraMs - ultimoWifiConectadoMs >= TEMPO_MAX_DESCONECTADO_MS) &&
                !obterEstadoRele(1) &&
                (WiFi.softAPgetStationNum() == 0)) {
                executarReinicioSeguro(NIVEL_LOG_AVISO,
                                       "WIFI_OFFLINE_1H",
                                       "Sem conexao Wi-Fi STA por 1h. Reiniciando radio fisico.");
            }
        }
    } else {
        ultimoWifiConectadoMs = agoraMs;
        wifiEstavaConectado   = false;
    }
}
