/**
 * registradorLog.cpp — Implementação do Módulo de Logs Persistentes (ADR-016)
 *
 * Gerencia a gravação circular/rotativa de eventos em memória Flash (LittleFS),
 * saída Serial padronizada (ADR-008), streaming HTTP de baixo consumo de RAM
 * e espelhamento via callback para o cliente MQTT (RF8, CA-11).
 */

#include "registradorLog.h"
#include "pinosHardware.h"
#include "relogioNtp.h"
#include <LittleFS.h>

// ---------------------------------------------------------------------------
// Caminhos dos arquivos de rotação no LittleFS (ADR-016)
// ---------------------------------------------------------------------------
static const char CAMINHO_LOG_ATUAL[]  = "/eventos.log";
static const char CAMINHO_LOG_ANTIGO[] = "/eventos.old";

// ---------------------------------------------------------------------------
// Estado interno do módulo
// ---------------------------------------------------------------------------
static bool armazenamentoFlashAtivo = false;
static bool emPublicacaoCallback    = false; // Previne recursão acidental com MQTT
static unsigned long ultimaGravacaoLimitadaMs = 0;
static bool primeiraGravacaoLimitadaRealizada = false;
static CallbackPublicacaoLogMqtt callbackMqtt = nullptr;

// ---------------------------------------------------------------------------
// Funções auxiliares internas
// ---------------------------------------------------------------------------

/**
 * Converte a enumeração NivelLog para o texto curto padronizado pelo ADR-008.
 */
static const char* converterNivelParaTexto(NivelLog nivel) {
    switch (nivel) {
        case NIVEL_LOG_AVISO: return "WARN";
        case NIVEL_LOG_ERRO:  return "ERROR";
        case NIVEL_LOG_INFO:
        default:              return "INFO";
    }
}

/**
 * Executa a rotação do arquivo ativo caso atinja TAMANHO_MAX_ARQUIVO_LOG (4 KB).
 * Garante uso máximo estrito de 8 KB na partição LittleFS de 64 KB (RF8.2).
 */
static void rotacionarArquivosSeNecessario() {
    if (!LittleFS.exists(CAMINHO_LOG_ATUAL)) {
        return;
    }

    File arquivoAtual = LittleFS.open(CAMINHO_LOG_ATUAL, "r");
    if (!arquivoAtual) {
        return;
    }

    size_t tamanhoAtual = arquivoAtual.size();
    arquivoAtual.close();

    if (tamanhoAtual >= TAMANHO_MAX_ARQUIVO_LOG) {
        if (LittleFS.exists(CAMINHO_LOG_ANTIGO)) {
            LittleFS.remove(CAMINHO_LOG_ANTIGO);
        }
        LittleFS.rename(CAMINHO_LOG_ATUAL, CAMINHO_LOG_ANTIGO);
        yield(); // Alimenta o WDT após operações de metadados no sistema de arquivos
    }
}

/**
 * Envia o conteúdo de um arquivo do LittleFS em pequenos fragmentos estáticos
 * para o cliente TCP conectado, evitando consumo de Heap.
 */
static void enviarArquivoEmBlocos(WiFiClient& clienteTcp, const char* caminhoArquivo) {
    if (!LittleFS.exists(caminhoArquivo)) {
        return;
    }

    File arquivo = LittleFS.open(caminhoArquivo, "r");
    if (!arquivo) {
        return;
    }

    uint8_t bufferBloco[128];
    while (arquivo.available() && clienteTcp.connected()) {
        size_t bytesLidos = arquivo.read(bufferBloco, sizeof(bufferBloco));
        if (bytesLidos == 0) {
            break;
        }
        clienteTcp.write(bufferBloco, bytesLidos);
        yield(); // Mantém a pilha Wi-Fi e o Watchdog saudáveis durante o envio
    }

    arquivo.close();
}

// ---------------------------------------------------------------------------
// Implementações públicas
// ---------------------------------------------------------------------------

void inicializarRegistradorLog(bool littleFsMontado) {
    armazenamentoFlashAtivo = littleFsMontado;
}

void definirCallbackPublicacaoLogMqtt(CallbackPublicacaoLogMqtt callback) {
    callbackMqtt = callback;
}

void registrarEventoLog(NivelLog nivel,
                        const char* categoria,
                        const char* mensagem,
                        bool limitarFrequenciaFlash) {
    unsigned long agoraMs = millis();
    uint32_t tempoAtivoSeg = (uint32_t)(agoraMs / 1000UL);

    // Obter horário atual (na Etapa 36 será substituído por buffer estático sem String)
    char carimboHora[12] = "--:--:--";
    String horaNtp = obterHoraFormatada();
    if (horaNtp.length() > 0) {
        strlcpy(carimboHora, horaNtp.c_str(), sizeof(carimboHora));
    }

    char linhaLog[192];
    snprintf(linhaLog,
             sizeof(linhaLog),
             "[%s | up:%us | %s | %s] %s",
             carimboHora,
             tempoAtivoSeg,
             converterNivelParaTexto(nivel),
             categoria ? categoria : "GERAL",
             mensagem ? mensagem : "");

    // 1. Saída imediata na porta Serial para bancada (ADR-008)
    Serial.println(linhaLog);

    // Verificar rate-limit para eventos sujeitos a rajadas (RF8.2)
    if (limitarFrequenciaFlash) {
        if (primeiraGravacaoLimitadaRealizada &&
            (agoraMs - ultimaGravacaoLimitadaMs < INTERVALO_MIN_LOG_REPETIDO_MS)) {
            return;
        }
        primeiraGravacaoLimitadaRealizada = true;
        ultimaGravacaoLimitadaMs = agoraMs;
    }

    // 2. Persistência rotativa em memória Flash LittleFS (ADR-016)
    if (armazenamentoFlashAtivo) {
        rotacionarArquivosSeNecessario();
        File arquivoLog = LittleFS.open(CAMINHO_LOG_ATUAL, "a");
        if (arquivoLog) {
            arquivoLog.println(linhaLog);
            arquivoLog.close();
        }
        yield();
    }

    // 3. Espelhamento em tempo real no tópico MQTT dedicado, se ativo (RF8.3)
    if (callbackMqtt != nullptr && !emPublicacaoCallback) {
        emPublicacaoCallback = true;
        callbackMqtt(linhaLog);
        emPublicacaoCallback = false;
    }
}

void transmitirLogsHttp(ESP8266WebServer& servidor) {
    if (!armazenamentoFlashAtivo) {
        servidor.send_P(200, "text/plain; charset=utf-8", PSTR("Sistema de arquivos LittleFS indisponivel.\n"));
        return;
    }

    size_t tamanhoTotal = 0;
    if (LittleFS.exists(CAMINHO_LOG_ANTIGO)) {
        File arqAntigo = LittleFS.open(CAMINHO_LOG_ANTIGO, "r");
        if (arqAntigo) {
            tamanhoTotal += arqAntigo.size();
            arqAntigo.close();
        }
    }
    if (LittleFS.exists(CAMINHO_LOG_ATUAL)) {
        File arqAtual = LittleFS.open(CAMINHO_LOG_ATUAL, "r");
        if (arqAtual) {
            tamanhoTotal += arqAtual.size();
            arqAtual.close();
        }
    }

    if (tamanhoTotal == 0) {
        servidor.send_P(200, "text/plain; charset=utf-8", PSTR("Nenhum evento registrado ate o momento.\n"));
        return;
    }

    servidor.sendHeader(F("Cache-Control"), F("no-store"));
    servidor.setContentLength(tamanhoTotal);
    servidor.send(200, "text/plain; charset=utf-8", "");

    WiFiClient clienteTcp = servidor.client();
    enviarArquivoEmBlocos(clienteTcp, CAMINHO_LOG_ANTIGO);
    enviarArquivoEmBlocos(clienteTcp, CAMINHO_LOG_ATUAL);
}

bool limparHistoricoLogs() {
    if (!armazenamentoFlashAtivo) {
        return false;
    }

    if (LittleFS.exists(CAMINHO_LOG_ANTIGO)) {
        LittleFS.remove(CAMINHO_LOG_ANTIGO);
    }
    if (LittleFS.exists(CAMINHO_LOG_ATUAL)) {
        LittleFS.remove(CAMINHO_LOG_ATUAL);
    }

    registrarEventoLog(NIVEL_LOG_INFO, "SISTEMA", "Historico de logs limpo pelo usuario.");
    return true;
}
