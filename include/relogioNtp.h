#pragma once

/**
 * relogioNtp.h — Interface do Módulo de Sincronização NTP Resiliente
 *
 * Gerencia o relógio do sistema sincronizado via NTP sem bloquear o Super Loop
 * quando o roteador ou a internet estiverem indisponíveis (RF1.2, RF1.3, ADR-017).
 *
 * Idioma: Português
 * Convenção: camelCase para funções e variáveis.
 */

#include "estruturas.h"

/**
 * Inicializa o cliente NTP com os parâmetros da configuração de rede (/network.json).
 * Realiza tentativa inicial apenas se houver conexão Wi-Fi STA ativa.
 */
void inicializarNtp(const ConfiguracaoRede& configRede);

/**
 * Atualiza o relógio NTP de forma resiliente no Super Loop.
 * Em caso de falha de internet, aplica backoff não-bloqueante de 60 segundos
 * (INTERVALO_RETRY_NTP_FALHA_MS) para jamais travar o controle do relé ou HTTP.
 */
void atualizarNtp();

/**
 * Retorna true se o relógio já obteve ao menos uma sincronização NTP válida desde o boot.
 * Usado para inibir disparos automáticos em horários fictícios pós-queda de energia (RF1.3).
 */
bool relogioNtpSincronizado();

/**
 * Escreve um carimbo compacto "DD/MM HH:MM:SS" (ou "--/-- --:--:--" se não sincronizado)
 * diretamente em um buffer estático, sem alocação dinâmica na Heap (ADR-016).
 */
void obterCarimboDataHoraCompacto(char* buffer, size_t tamanhoMax);

/**
 * Retorna a hora atual formatada como "HH:MM:SS" (ou "--:--:--" antes do primeiro sync).
 */
String obterHoraFormatada();

/**
 * Retorna a data atual formatada para exibição no painel web.
 */
String obterDataFormatada();

/**
 * Converte o horário atual em minutos desde meia-noite (0–1439).
 */
int obterMinutosDesdeMeiaNoite();
