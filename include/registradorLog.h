#pragma once

/**
 * registradorLog.h — Interface do Módulo de Registro Persistente de Eventos
 *
 * Provê auditoria pós-falha e observabilidade em campo para o ESP-01S quando
 * não há conversor USB-Serial conectado (RF8, CA-11, ADR-008, ADR-016).
 *
 * Arquitetura enxuta para microcontrolador com 1MB de Flash:
 *   - Formatação estática via snprintf (zero alocação dinâmica de String).
 *   - Persistência rotativa em dois arquivos no LittleFS (/eventos.log e
 *     /eventos.old) limitada a 4 KB por arquivo (máximo de 8 KB totais).
 *   - Proteção contra desgaste da memória Flash via limitação de taxa
 *     (rate limiting) em eventos sujeitos a rajadas (ruído elétrico/rede).
 *   - Streaming HTTP direto da Flash para o cliente web em pequenos blocos.
 *   - Hook desacoplado para publicação assíncrona em tópico MQTT dedicado.
 *
 * Idioma: Português
 * Convenção: PascalCase para enumerações, camelCase para funções/variáveis,
 *            SCREAMING_SNAKE_CASE para constantes.
 */

#include <Arduino.h>
#include <ESP8266WebServer.h>

/**
 * Níveis de severidade padronizados conforme ADR-008 e ADR-016.
 */
enum NivelLog : uint8_t {
    NIVEL_LOG_INFO  = 0,
    NIVEL_LOG_AVISO = 1,
    NIVEL_LOG_ERRO  = 2
};

/**
 * Assinatura de callback opcional para espelhamento de entradas de log no MQTT.
 * Evita dependência circular entre registradorLog e clienteMqtt.
 */
typedef void (*CallbackPublicacaoLogMqtt)(const char* linhaFormatada);

/**
 * Inicializa o subsistema de logs persistentes.
 * Deve ser invocada no setup() imediatamente após a montagem do LittleFS.
 *
 * @param littleFsMontado true se a partição LittleFS foi montada com sucesso.
 */
void inicializarRegistradorLog(bool littleFsMontado);

/**
 * Registra um callback externo para publicar logs em tempo real via MQTT.
 *
 * @param callback Ponteiro para a função de publicação no módulo MQTT.
 */
void definirCallbackPublicacaoLogMqtt(CallbackPublicacaoLogMqtt callback);

/**
 * Registra um evento na Serial, persiste no LittleFS e espelha no MQTT.
 *
 * @param nivel                  Severidade do evento (INFO, AVISO ou ERRO).
 * @param categoria              Rótulo curto da origem (ex: "BOOT", "RELE", "SEGURANCA").
 * @param mensagem               Descrição clara do evento ocorrido.
 * @param limitarFrequenciaFlash Se true, aplica rate-limit antes de gravar na Flash/MQTT
 *                               para evitar desgaste da memória em rajadas de eventos.
 */
void registrarEventoLog(NivelLog nivel,
                        const char* categoria,
                        const char* mensagem,
                        bool limitarFrequenciaFlash = false);

/**
 * Transmite o histórico completo (/eventos.old seguido de /eventos.log)
 * diretamente do LittleFS para o navegador em blocos estáticos de 128 bytes,
 * alimentando o Watchdog Timer com yield() sem alocar o arquivo na RAM.
 *
 * @param servidor Instância ativa do ESP8266WebServer atendendo a requisição.
 */
void transmitirLogsHttp(ESP8266WebServer& servidor);

/**
 * Remove os arquivos de histórico de logs do LittleFS e registra a limpeza.
 *
 * @return true se a operação foi concluída com sucesso.
 */
bool limparHistoricoLogs();
