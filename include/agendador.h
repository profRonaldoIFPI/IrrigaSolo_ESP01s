#pragma once

/**
 * agendador.h — Interface do Motor de Agendamento e Proteção Física do Relé
 *
 * Módulo central do firmware. Responsável por:
 *   - Inicializar o relé em estado seguro (ADR-007, CA-01)
 *   - Avaliar as sessões de irrigação via Super Loop polling (ADR-005, ADR-011)
 *   - Executar incondicionalmente o limite manual de 10 minutos (RF1.4, ADR-017)
 *   - Supervisionar fisicamente o pino GPIO 0 contra ruído elétrico (RF6.3, CA-08)
 *     e contra retenção térmica acima de 11 minutos contínuos (RF6.4, CA-10, ADR-017)
 *   - Garantir desligamento seguro antes de reinicializações (RF6.4, ADR-017)
 *
 * Idioma: Português
 * Convenção: camelCase para funções e variáveis, PascalCase para structs.
 */

#include "estruturas.h"

/**
 * Configura o pino GPIO do relé como OUTPUT e o força imediatamente para LOW.
 * Deve ser a primeira instrução de setup() (ADR-007, CA-01).
 */
void inicializarReles();

/**
 * Informa ao motor se a configuração de agendamentos (/irrigation.json) está válida.
 * Pode ser atualizada em tempo de execução ao salvar horários via Web ou MQTT (CA-05).
 *
 * @param configurada true para habilitar agendamentos automáticos, false para inibir (RF6.2).
 */
void definirIrrigacaoConfigurada(bool configurada);

/**
 * Retorna se o motor de agendamentos automáticos está habilitado com configuração válida.
 */
bool obterIrrigacaoConfigurada();

/**
 * Avalia sessões agendadas (quando habilitadas e com relógio sincronizado) e
 * aplica o temporizador de segurança do controle manual a cada ciclo de 1s.
 *
 * @param configIrrigacao     Configuração completa das 6 sessões de irrigação.
 * @param minutoAtual         Minutos desde meia-noite (0–1439), obtido do NTP.
 * @param relogioSincronizado true se o NTP já obteve ao menos uma leitura válida (RF1.3).
 */
void avaliarAgendamentos(const ConfiguracaoIrrigacao& configIrrigacao,
                         int minutoAtual,
                         bool relogioSincronizado = true);

/**
 * Solicita acionamento ou desligamento manual da válvula com desacoplamento de 150ms.
 * Chamadas repetidas de ativação com a válvula já aberta não reiniciam o timer de 10 min (RF1.4).
 *
 * @param canal  Número do canal (1).
 * @param estado true para ligar, false para desligar.
 * @param origem Identificador textual da origem para registro em log (ex: "MANUAL_WEB").
 */
void controleManual(uint8_t canal, bool estado, const char* origem = "MANUAL");

/**
 * Processa acionamentos físicos pendentes com desacoplamento assíncrono de 150ms (ADR-015).
 * Deve ser invocada a cada iteração do Super Loop.
 */
void processarAcionamentoRele();

/**
 * Força o desligamento físico imediato da válvula e limpa estados pendentes.
 * Obrigatório antes de qualquer ESP.restart() ou reconfiguração bloqueante (RF6.4, ADR-017).
 *
 * @param motivo Rótulo do motivo de segurança para auditoria no log persistente.
 */
void desligarReleSeguranca(const char* motivo);

/**
 * Retorna o estado lógico/intencional atual do relé para UI e telemetria.
 *
 * @param canal Número do canal (1).
 * @return true se ligado (ou com acionamento pendente), false se desligado.
 */
bool obterEstadoRele(uint8_t canal);

/**
 * Retorna se a bobina encontra-se em bloqueio obrigatório de resfriamento térmico.
 */
bool obterEstadoBloqueioTermico();

/**
 * Retorna o total acumulado de disparos espúrios por ruído elétrico debelados.
 */
uint32_t obterContadorDisparosEspurios();

/**
 * Inspeciona o pino físico GPIO 0 a cada ciclo do Super Loop:
 *   1. Desliga instantaneamente em caso de ruído elétrico não autorizado (RF6.3, CA-08).
 *   2. Atua como disjuntor térmico físico (Hard Cutoff) se o pino permanecer em HIGH
 *      por 11 minutos contínuos, impondo 10 minutos de resfriamento (RF6.4, CA-10, ADR-017).
 */
void verificarEProtegerEstadoReleFisico();

/**
 * Obtém o horário de início ("HH:MM") da próxima irrigação programada.
 */
void obterProximaIrrigacao(const ConfiguracaoIrrigacao& config,
                           int minutoAtual,
                           char* buffer,
                           size_t maxLen);

/**
 * Obtém o horário de início ("HH:MM") da última irrigação realizada ou programada.
 */
void obterUltimaIrrigacao(const ConfiguracaoIrrigacao& config,
                          int minutoAtual,
                          char* buffer,
                          size_t maxLen);
