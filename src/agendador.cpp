/**
 * agendador.cpp — Implementação do Motor de Agendamento e Blindagem Física do Relé
 *
 * Concentra a lógica de decisão temporal (ADR-005), fracionamento térmico de
 * sessões longas (ADR-011), desacoplamento assíncrono de 150ms contra EMI (ADR-015),
 * proteção anti-ruído no GPIO 0 (ADR-012) e disjuntor térmico físico global
 * de última instância (ADR-017, RF6.4, CA-10).
 */

#include "agendador.h"
#include <Arduino.h>
#include "relogioNtp.h"
#include "registradorLog.h"

// ---------------------------------------------------------------------------
// Estado interno do módulo (convenção camelCase em Português)
// ---------------------------------------------------------------------------

/** Horário "HH:MM" da última abertura real da válvula registrado em RAM */
static char horarioUltimaIrrigacaoRam[6] = "--:--";

/** Indica se /irrigation.json foi carregado ou salvo com sucesso (RF6.2, CA-05) */
static bool irrigacaoConfigurada = false;

/** Controle de transição automática e override manual (RF1.4, RF4.1) */
static bool ultimoEstadoAgendado  = false;
static bool overrideManualAtivo   = false;
static bool estadoOverrideManual  = false;
static unsigned long tempoInicioManualMs = 0;
static char origemManualAtual[20] = "MANUAL";

/** Desacoplamento assíncrono do chaveamento físico no GPIO 0 (ADR-015) */
static bool acionamentoPendente = false;
static bool estadoPendente      = false;
static unsigned long tempoSolicitacaoAcionamentoMs = 0;

/** Proteção anti-ruído elétrico e supervisão térmica física da bobina (ADR-012, ADR-017) */
static uint32_t contadorDisparosEspurios = 0;
static bool estadoAutorizadoAtual        = false;
static bool releEstavaLigadoFisico       = false;
static unsigned long inicioReleLigadoFisicoMs = 0;

/** Bloqueio obrigatório de resfriamento após corte térmico global (RF6.4, CA-10) */
static bool bloqueioTermicoAtivo = false;
static unsigned long inicioBloqueioTermicoMs = 0;

// Protótipo interno
static void setarEstadoReleFisico(bool ligado, const char* origem);

// ---------------------------------------------------------------------------
// Funções auxiliares internas
// ---------------------------------------------------------------------------

/**
 * Converte uma string "HH:MM" para minutos desde meia-noite (0–1439).
 * Retorna -1 caso o formato seja inválido.
 */
static int converterHorarioParaMinutos(const char* horario) {
    if (horario == nullptr || strlen(horario) < 5 || horario[2] != ':') {
        return -1;
    }

    if (horario[0] < '0' || horario[0] > '9' ||
        horario[1] < '0' || horario[1] > '9' ||
        horario[3] < '0' || horario[3] > '9' ||
        horario[4] < '0' || horario[4] > '9') {
        return -1;
    }

    int horas   = (horario[0] - '0') * 10 + (horario[1] - '0');
    int minutos = (horario[3] - '0') * 10 + (horario[4] - '0');

    if (horas < 0 || horas > 23 || minutos < 0 || minutos > 59) {
        return -1;
    }

    return horas * 60 + minutos;
}

/**
 * Retorna o pino GPIO correspondente ao canal informado.
 */
static uint8_t obterPinoDoCanal(uint8_t canal) {
    switch (canal) {
        case 1:  return PINO_RELE_CANAL_1;
        default: return 0xFF;
    }
}

/**
 * Calcula a janela total expandida (esticada) para sessões > 10 minutos,
 * acomodando os ciclos de 5 min ligado + 10 min desligado (RF1.1, ADR-011).
 */
static int obterDuracaoEsticada(int duracao) {
    if (duracao <= 10) {
        return duracao;
    }
    int quociente = duracao / 5;
    int resto     = duracao % 5;
    if (resto == 0) {
        return (quociente - 1) * 15 + 5;
    }
    return quociente * 15 + resto;
}

/**
 * Função centralizada que efetua a escrita elétrica no GPIO 0 e audita em log
 * toda abertura e fechamento da válvula solenoide com cálculo de tempo ativo.
 */
static void setarEstadoReleFisico(bool ligado, const char* origem) {
    // Barreira absoluta: jamais energizar a bobina durante resfriamento obrigatório (RF6.4)
    if (ligado && bloqueioTermicoAtivo) {
        ligado = false;
    }

    estadoAutorizadoAtual = ligado;
    bool estadoAnterior = (digitalRead(PINO_RELE_CANAL_1) == ESTADO_RELE_LIGADO);

    if (ligado != estadoAnterior) {
        unsigned long agoraMs = millis();
        digitalWrite(PINO_RELE_CANAL_1, ligado ? ESTADO_RELE_LIGADO : ESTADO_RELE_DESLIGADO);

        if (!estadoAnterior && ligado) {
            releEstavaLigadoFisico   = true;
            inicioReleLigadoFisicoMs = agoraMs;

            String horaCompleta = obterHoraFormatada();
            if (horaCompleta.length() >= 5) {
                strlcpy(horarioUltimaIrrigacaoRam, horaCompleta.c_str(), sizeof(horarioUltimaIrrigacaoRam));
            }

            char mensagemLog[112];
            snprintf(mensagemLog,
                     sizeof(mensagemLog),
                     "Valvula LIGADA (origem: %s).",
                     origem ? origem : "DESCONHECIDA");
            registrarEventoLog(NIVEL_LOG_INFO, "RELE", mensagemLog);
        } else if (estadoAnterior && !ligado) {
            uint32_t segundosLigada = releEstavaLigadoFisico
                                          ? (uint32_t)((agoraMs - inicioReleLigadoFisicoMs) / 1000UL)
                                          : 0;
            releEstavaLigadoFisico = false;

            char mensagemLog[128];
            snprintf(mensagemLog,
                     sizeof(mensagemLog),
                     "Valvula DESLIGADA (origem: %s, tempo ativa: %us).",
                     origem ? origem : "DESCONHECIDA",
                     segundosLigada);
            registrarEventoLog(NIVEL_LOG_INFO, "RELE", mensagemLog);
        }
    }
}

// ---------------------------------------------------------------------------
// Implementações públicas
// ---------------------------------------------------------------------------

void inicializarReles() {
    // ADR-007 / CA-01: Primeira instrução executada no boot antes de Serial, LittleFS ou Wi-Fi.
    pinMode(PINO_RELE_CANAL_1, OUTPUT);
    digitalWrite(PINO_RELE_CANAL_1, ESTADO_RELE_DESLIGADO);

    estadoAutorizadoAtual  = false;
    releEstavaLigadoFisico = false;
    bloqueioTermicoAtivo   = false;
}

void definirIrrigacaoConfigurada(bool configurada) {
    irrigacaoConfigurada = configurada;
}

bool obterIrrigacaoConfigurada() {
    return irrigacaoConfigurada;
}

bool obterEstadoBloqueioTermico() {
    return bloqueioTermicoAtivo;
}

uint32_t obterContadorDisparosEspurios() {
    return contadorDisparosEspurios;
}

void verificarEProtegerEstadoReleFisico() {
    unsigned long agoraMs = millis();

    // 1. Verificar término da janela obrigatória de resfriamento de 10 minutos (RF6.4, CA-10)
    if (bloqueioTermicoAtivo && (agoraMs - inicioBloqueioTermicoMs >= TEMPO_RESFRIAMENTO_OBRIGATORIO_MS)) {
        bloqueioTermicoAtivo = false;
        registrarEventoLog(NIVEL_LOG_INFO,
                           "SEGURANCA",
                           "Resfriamento obrigatorio de 10 min concluido. Valvula liberada.");
    }

    bool pinoFisicoLigado = (digitalRead(PINO_RELE_CANAL_1) == ESTADO_RELE_LIGADO);

    // 2. Proteção imediata contra disparos espúrios por EMI no GPIO 0 (RF6.3, CA-08)
    if (pinoFisicoLigado && (!estadoAutorizadoAtual || bloqueioTermicoAtivo)) {
        digitalWrite(PINO_RELE_CANAL_1, ESTADO_RELE_DESLIGADO);
        estadoAutorizadoAtual  = false;
        releEstavaLigadoFisico = false;
        contadorDisparosEspurios++;

        char msgEspurio[128];
        snprintf(msgEspurio,
                 sizeof(msgEspurio),
                 "Disparo espurio no GPIO 0 desligado imediatamente! Total: %u",
                 contadorDisparosEspurios);
        registrarEventoLog(NIVEL_LOG_ERRO, "ANTI_RUIDO", msgEspurio, true);
        return;
    }

    // 3. Disjuntor Térmico Físico Global (Hard Cutoff em 11 min contínuos — RF6.4, ADR-017)
    if (pinoFisicoLigado) {
        if (!releEstavaLigadoFisico) {
            releEstavaLigadoFisico   = true;
            inicioReleLigadoFisicoMs = agoraMs;
        } else if (agoraMs - inicioReleLigadoFisicoMs >= TEMPO_MAX_BOBINA_CONTINUO_MS) {
            digitalWrite(PINO_RELE_CANAL_1, ESTADO_RELE_DESLIGADO);
            estadoAutorizadoAtual  = false;
            releEstavaLigadoFisico = false;
            overrideManualAtivo    = false;
            estadoOverrideManual   = false;
            acionamentoPendente    = false;
            bloqueioTermicoAtivo   = true;
            inicioBloqueioTermicoMs = agoraMs;

            registrarEventoLog(NIVEL_LOG_ERRO,
                               "SEGURANCA",
                               "CORTE TERMICO GLOBAL! Pino HIGH por 11 min continuos. Bloqueado por 10 min.");
            return;
        }
    } else {
        releEstavaLigadoFisico = false;
    }
}

void avaliarAgendamentos(const ConfiguracaoIrrigacao& configIrrigacao,
                         int minutoAtual,
                         bool relogioSincronizado) {
    bool canal1DeveEstarLigado = false;

    // Agendamentos automáticos só operam com /irrigation.json válido (RF6.2)
    // e após ao menos uma sincronização NTP válida (RF1.3, ADR-017).
    if (irrigacaoConfigurada && relogioSincronizado && !bloqueioTermicoAtivo) {
        for (uint8_t i = 0; i < MAX_SESSOES_POR_CANAL; i++) {
            const SessaoIrrigacao& sessao = configIrrigacao.canal1[i];
            if (!sessao.habilitada || sessao.duracao == 0) {
                continue;
            }

            int minutosInicio = converterHorarioParaMinutos(sessao.inicio);
            if (minutosInicio < 0) {
                continue;
            }

            int duracaoEsticada = obterDuracaoEsticada(sessao.duracao);
            if (minutoAtual >= minutosInicio && minutoAtual < (minutosInicio + duracaoEsticada)) {
                if (sessao.duracao > 10) {
                    int minutoRelativo = minutoAtual - minutosInicio;
                    canal1DeveEstarLigado = (minutoRelativo % 15) < 5;
                } else {
                    canal1DeveEstarLigado = true;
                }
                break;
            }
        }
    }

    // Transição de agendamento encerra eventual override manual anterior
    if (canal1DeveEstarLigado != ultimoEstadoAgendado) {
        overrideManualAtivo  = false;
        ultimoEstadoAgendado = canal1DeveEstarLigado;
    }

    // Temporizador de segurança do acionamento manual (10 min — RF1.4, ADR-017).
    // Executa INCONDICIONALMENTE mesmo sem /irrigation.json ou sem NTP!
    if (overrideManualAtivo && estadoOverrideManual) {
        if (millis() - tempoInicioManualMs >= DURACAO_MAX_MANUAL_MS) {
            estadoOverrideManual = false;
            acionamentoPendente  = false;
            registrarEventoLog(NIVEL_LOG_AVISO,
                               "SEGURANCA",
                               "Limite manual de 10 minutos atingido. Desligando solenoide.");
            setarEstadoReleFisico(false, "TIMEOUT_MANUAL_10M");
            return;
        }
    }

    // Respeita janela de desacoplamento assíncrono de 150ms (ADR-015)
    if (acionamentoPendente) {
        return;
    }

    bool estadoFinal = overrideManualAtivo ? estadoOverrideManual : canal1DeveEstarLigado;
    const char* origemEstado = overrideManualAtivo ? origemManualAtual : "AGENDADO";
    setarEstadoReleFisico(estadoFinal, origemEstado);
}

void controleManual(uint8_t canal, bool estado, const char* origem) {
    uint8_t pino = obterPinoDoCanal(canal);
    if (pino == 0xFF) {
        registrarEventoLog(NIVEL_LOG_ERRO, "RELE", "Tentativa de controle manual em canal invalido.");
        return;
    }

    if (estado && bloqueioTermicoAtivo) {
        registrarEventoLog(NIVEL_LOG_AVISO,
                           "SEGURANCA",
                           "Comando manual LIGAR recusado: bobina em resfriamento obrigatorio.");
        return;
    }

    // RF1.4 / ADR-017: Não reiniciar o cronômetro de 10 minutos caso a válvula já esteja aberta!
    // Se ela já estava aberta fisicamente (ex: por agendamento), herda o instante real em que abriu.
    bool valvulaJaAberta = (digitalRead(PINO_RELE_CANAL_1) == ESTADO_RELE_LIGADO) ||
                           (overrideManualAtivo && estadoOverrideManual) ||
                           (acionamentoPendente && estadoPendente);

    if (estado && !valvulaJaAberta) {
        tempoInicioManualMs = millis();
    } else if (estado && releEstavaLigadoFisico && !overrideManualAtivo) {
        tempoInicioManualMs = inicioReleLigadoFisicoMs;
    }

    overrideManualAtivo  = true;
    estadoOverrideManual = estado;
    strlcpy(origemManualAtual, origem ? origem : "MANUAL", sizeof(origemManualAtual));

    // ADR-015: Agenda chaveamento físico para 150ms após o término do tráfego TCP/MQTT
    acionamentoPendente           = true;
    estadoPendente                = estado;
    tempoSolicitacaoAcionamentoMs = millis();
}

void processarAcionamentoRele() {
    if (acionamentoPendente &&
        (millis() - tempoSolicitacaoAcionamentoMs >= ATRASO_DESACOPLAMENTO_RELE_MS)) {
        acionamentoPendente = false;
        setarEstadoReleFisico(estadoPendente, origemManualAtual);
    }
}

void desligarReleSeguranca(const char* motivo) {
    overrideManualAtivo  = false;
    estadoOverrideManual = false;
    acionamentoPendente  = false;
    estadoPendente       = false;

    if (digitalRead(PINO_RELE_CANAL_1) == ESTADO_RELE_LIGADO || estadoAutorizadoAtual) {
        setarEstadoReleFisico(false, motivo ? motivo : "SEGURANCA");
    } else {
        digitalWrite(PINO_RELE_CANAL_1, ESTADO_RELE_DESLIGADO);
        estadoAutorizadoAtual = false;
    }
}

bool obterEstadoRele(uint8_t canal) {
    uint8_t pino = obterPinoDoCanal(canal);
    if (pino == 0xFF) {
        return false;
    }
    if (acionamentoPendente) {
        return estadoPendente && !bloqueioTermicoAtivo;
    }
    return digitalRead(pino) == ESTADO_RELE_LIGADO;
}

void obterProximaIrrigacao(const ConfiguracaoIrrigacao& config,
                           int minutoAtual,
                           char* buffer,
                           size_t maxLen) {
    if (minutoAtual < 0) {
        strlcpy(buffer, "--:--", maxLen);
        return;
    }

    int menorDiferenca = 9999;
    const SessaoIrrigacao* proximaSessao = nullptr;

    for (uint8_t i = 0; i < MAX_SESSOES_POR_CANAL; i++) {
        const SessaoIrrigacao& sessao = config.canal1[i];
        if (!sessao.habilitada || sessao.duracao == 0) continue;

        int minutosInicio = converterHorarioParaMinutos(sessao.inicio);
        if (minutosInicio < 0) continue;

        int diferenca = minutosInicio - minutoAtual;
        if (diferenca <= 0) {
            diferenca += 1440;
        }

        if (diferenca < menorDiferenca) {
            menorDiferenca = diferenca;
            proximaSessao  = &sessao;
        }
    }

    if (proximaSessao != nullptr) {
        strlcpy(buffer, proximaSessao->inicio, maxLen);
    } else {
        strlcpy(buffer, "--:--", maxLen);
    }
}

void obterUltimaIrrigacao(const ConfiguracaoIrrigacao& config,
                          int minutoAtual,
                          char* buffer,
                          size_t maxLen) {
    if (strcmp(horarioUltimaIrrigacaoRam, "--:--") != 0) {
        strlcpy(buffer, horarioUltimaIrrigacaoRam, maxLen);
        return;
    }

    if (minutoAtual < 0) {
        strlcpy(buffer, "--:--", maxLen);
        return;
    }

    int menorDiferenca = 9999;
    const SessaoIrrigacao* ultimaSessao = nullptr;

    for (uint8_t i = 0; i < MAX_SESSOES_POR_CANAL; i++) {
        const SessaoIrrigacao& sessao = config.canal1[i];
        if (!sessao.habilitada || sessao.duracao == 0) continue;

        int minutosInicio = converterHorarioParaMinutos(sessao.inicio);
        if (minutosInicio < 0) continue;

        int diferenca = minutoAtual - minutosInicio;
        if (diferenca < 0) {
            diferenca += 1440;
        }

        if (diferenca < menorDiferenca) {
            menorDiferenca = diferenca;
            ultimaSessao   = &sessao;
        }
    }

    if (ultimaSessao != nullptr) {
        strlcpy(buffer, ultimaSessao->inicio, maxLen);
    } else {
        strlcpy(buffer, "--:--", maxLen);
    }
}
