/*
 * =====================================================================================
 * Filename:  lorawan_task.c
 * Description:  Implementação da Task LoRaWAN (Stack LoRaMac-node)
 * =====================================================================================
*/

#include "lorawan_task.h"
#include "LoRaMac.h"
#include "Region.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "pico/stdlib.h" // Necessário para printf

// ============================================================================
// 1. CREDENCIAIS LORAWAN (EDITAR AQUI!)
// ============================================================================

// DevEUI: Identificador único (LSB - Byte MENOS significativo primeiro)
// Exemplo: Se no servidor é AA BB CC 11 22 33, aqui fica { 0x33, 0x22, 0x11, 0xCC, 0xBB, 0xAA ... }
static uint8_t DevEui[] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

// JoinEUI (antigo AppEUI): Identificador da Aplicação (LSB)
static uint8_t JoinEui[] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

// AppKey: Chave de Criptografia (MSB - Byte MAIS significativo primeiro - IGUAL ao servidor)
static uint8_t AppKey[] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };


// ============================================================================
// 2. VARIÁVEIS DE CONTROLE
// ============================================================================

extern SemaphoreHandle_t xLoRaInitSemaphore; // Semáforo definido no main.cpp
static bool is_joined = false;

// ============================================================================
// 3. CALLBACKS DA STACK
// ============================================================================

// Callback de confirmação de envio (UpLink)
static void McpsConfirm( McpsConfirm_t *mcpsConfirm ) {
    if (mcpsConfirm->Status == LORAMAC_EVENT_INFO_STATUS_OK) {
        printf("[LoRaWAN] Upload Confirmado (ACK/Sent)!\n");
    } else {
        printf("[LoRaWAN] Erro no Upload. Status: %d\n", mcpsConfirm->Status);
    }
}

// Callback de recebimento de dados (DownLink)
static void McpsIndication( McpsIndication_t *mcpsIndication ) {
    if (mcpsIndication->Status == LORAMAC_EVENT_INFO_STATUS_OK) {
        // Verifica se há dados reais no pacote
        if (mcpsIndication->RxData == true && mcpsIndication->BufferSize > 0) {
            printf("[LoRaWAN] Downlink Recebido na porta %d: ", mcpsIndication->Port);
            
            // Imprime o payload em HEX para debug
            for(uint8_t i = 0; i < mcpsIndication->BufferSize; i++) {
                printf("%02X ", mcpsIndication->Buffer[i]);
            }
            printf("\n");
        }
    }
}

// Callback de confirmação de JOIN
static void MlmeConfirm( MlmeConfirm_t *mlmeConfirm ) {
    if (mlmeConfirm->MlmeRequest == MLME_JOIN) {
        if (mlmeConfirm->Status == LORAMAC_EVENT_INFO_STATUS_OK) {
            printf("\n[LoRaWAN] >>> JOIN ACEITO! CONECTADO! <<<\n");
            is_joined = true;
            
            // Avisa a task principal que pode começar a enviar sensores
            if(xLoRaInitSemaphore != NULL) {
                xSemaphoreGive(xLoRaInitSemaphore);
            }
        } else {
            printf("[LoRaWAN] Join Falhou. Tentando novamente...\n");
            // A stack tenta rejoin automaticamente
        }
    }
}

// ============================================================================
// 4. TASK LORAWAN
// ============================================================================

void vLoRaWanTask(void *pvParameters) {
    LoRaMacPrimitives_t LoRaMacPrimitives;
    LoRaMacCallback_t LoRaMacCallbacks;
    MibRequestConfirm_t mibReq;

    // Vincula os callbacks
    LoRaMacPrimitives.MacMcpsConfirm = McpsConfirm;
    LoRaMacPrimitives.MacMcpsIndication = McpsIndication;
    LoRaMacPrimitives.MacMlmeConfirm = MlmeConfirm;
    LoRaMacCallbacks.GetBatteryLevel = NULL;
    LoRaMacCallbacks.GetTemperatureLevel = NULL;

    printf("[LoRaWAN] Inicializando Stack (Region AU915)...\n");
    
    // Inicialização
    LoRaMacStatus_t status = LoRaMacInitialization(&LoRaMacPrimitives, &LoRaMacCallbacks, LORAMAC_REGION_AU915);
    if (status != LORAMAC_STATUS_OK) {
        printf("[LoRaWAN] ERRO FATAL: Falha ao iniciar LoRaMac. Verifique SPI/Pinos.\n");
        vTaskDelete(NULL);
    }

    // Configuração das Chaves (OTAA)
    mibReq.Type = MIB_DEV_EUI; mibReq.Param.DevEui = DevEui; LoRaMacMibSetRequestConfirm(&mibReq);
    mibReq.Type = MIB_JOIN_EUI; mibReq.Param.JoinEui = JoinEui; LoRaMacMibSetRequestConfirm(&mibReq);
    mibReq.Type = MIB_NWK_KEY; mibReq.Param.NwkKey = AppKey; LoRaMacMibSetRequestConfirm(&mibReq);
    mibReq.Type = MIB_APP_KEY; mibReq.Param.AppKey = AppKey; LoRaMacMibSetRequestConfirm(&mibReq);

    // Rede Pública (TTN = true)
    mibReq.Type = MIB_PUBLIC_NETWORK; mibReq.Param.EnablePublicNetwork = true; LoRaMacMibSetRequestConfirm(&mibReq);

    // Inicia o processo de Join
    MlmeReq_t mlmeReq;
    mlmeReq.Type = MLME_JOIN;
    mlmeReq.Req.Join.Datarate = DR_2; // DR2 é um bom padrão inicial para AU915
    LoRaMacMlmeRequest(&mlmeReq);

    printf("[LoRaWAN] Join Request enviado...\n");

    while (1) {
        // Processa a máquina de estados da Stack
        LoRaMacProcess(); 
        // Delay para o FreeRTOS respirar (10ms)
        vTaskDelay(pdMS_TO_TICKS(10)); 
    }
}

// ============================================================================
// 5. FUNÇÃO DE ENVIO EXTERNA
// ============================================================================

void LoRaWan_Send(uint8_t *data, uint8_t size) {
    if (!is_joined) {
        printf("[LoRaWAN] Aviso: Tentativa de envio sem estar conectado.\n");
        return;
    }

    McpsReq_t mcpsReq;
    LoRaMacTxInfo_t txInfo;

    // Verifica se o Duty Cycle permite enviar agora
    if (LoRaMacQueryTxPossible(size, &txInfo) != LORAMAC_STATUS_OK) {
        printf("[LoRaWAN] Erro: Duty Cycle cheio ou Payload muito grande.\n");
        return;
    }

    mcpsReq.Type = MCPS_UNCONFIRMED; // Unconfirmed economiza bateria
    mcpsReq.Req.Unconfirmed.fPort = 1;
    mcpsReq.Req.Unconfirmed.fBuffer = data;
    mcpsReq.Req.Unconfirmed.fBufferSize = size;
    mcpsReq.Req.Unconfirmed.Datarate = DR_2; 

    LoRaMacStatus_t status = LoRaMacMcpsRequest(&mcpsReq);
    if (status == LORAMAC_STATUS_OK) {
        printf("[LoRaWAN] Pacote enfileirado.\n");
    } else {
        printf("[LoRaWAN] Erro ao enfileirar: %d\n", status);
    }
}